#define IMGUI_DEFINE_MATH_OPERATORS
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "splash.h"

#include <windows.h>
#include <shellapi.h>
#include <mfobjects.h>
#include <mfidl.h>
#include <mfapi.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>

#include <imgui/imgui.h>
#include <stb_image.h>

#include <features/config/config.h>
#include <settings.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
    using Microsoft::WRL::ComPtr;
    using steady_clock_t = std::chrono::steady_clock;

    constexpr float k_fade_in_seconds = 0.62f;
    constexpr float k_close_seconds = 0.52f;
    constexpr float k_image_seconds = 2.55f;
    constexpr float k_video_seconds = 4.2f;
    constexpr float k_procedural_seconds = 3.0f;
    constexpr int k_max_playlist_items = 3;

    std::string exe_directory()
    {
        char buffer[MAX_PATH]{};
        const DWORD length = GetModuleFileNameA(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        if (length == 0 || length >= std::size(buffer))
            return ".";

        return std::filesystem::path(std::string(buffer, length)).parent_path().string();
    }

    std::string resolve_path(const std::string& value)
    {
        if (value.empty())
            return (std::filesystem::path(exe_directory()) / "splash").string();

        const std::filesystem::path path(value);
        if (path.is_absolute())
            return path.lexically_normal().string();

        return (std::filesystem::path(exe_directory()) / path).lexically_normal().string();
    }

    std::wstring widen(const std::string& value)
    {
        if (value.empty())
            return {};

        const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
        if (length <= 0)
            return {};

        std::wstring result(static_cast<std::size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), length);
        return result;
    }

    std::string lower_extension(const std::filesystem::path& path)
    {
        std::string extension = path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return extension;
    }

    bool is_image_extension(const std::string& extension)
    {
        return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
            extension == ".bmp" || extension == ".tga" || extension == ".gif";
    }

    bool is_video_extension(const std::string& extension)
    {
        return extension == ".mp4" || extension == ".m4v" || extension == ".wmv" ||
            extension == ".avi" || extension == ".mov" || extension == ".mkv";
    }

    ID3D11ShaderResourceView* create_image_view(
        ID3D11Device* device,
        const std::string& path,
        int& width,
        int& height)
    {
        width = 0;
        height = 0;
        if (!device)
            return nullptr;

        int channels = 0;
        unsigned char* pixels = stbi_load(path.c_str(), &width, &height, &channels, 4);
        if (!pixels || width <= 0 || height <= 0)
        {
            if (pixels)
                stbi_image_free(pixels);
            return nullptr;
        }

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initial{};
        initial.pSysMem = pixels;
        initial.SysMemPitch = static_cast<UINT>(width * 4);
        initial.SysMemSlicePitch = static_cast<UINT>(width * height * 4);

        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        const HRESULT texture_result = device->CreateTexture2D(&desc, &initial, &texture);
        if (SUCCEEDED(texture_result) && texture)
        {
            device->CreateShaderResourceView(texture, nullptr, &view);
            texture->Release();
        }

        stbi_image_free(pixels);
        return view;
    }

    void release_view(ID3D11ShaderResourceView*& view)
    {
        if (view)
        {
            view->Release();
            view = nullptr;
        }
    }

    struct media_item_t
    {
        std::string path;
        bool video = false;
        float duration = k_image_seconds;
    };

    struct frame_t
    {
        std::vector<unsigned char> pixels;
        int width = 0;
        int height = 0;
        unsigned long long serial = 0;
    };

    class video_decoder
    {
    public:
        video_decoder(ID3D11Device* device, ID3D11DeviceContext* context)
            : device_(device), context_(context)
        {
        }

        ~video_decoder()
        {
            stop();
            release_texture();
        }

        bool open(const std::string& path)
        {
            stop();
            release_texture();

            {
                std::lock_guard<std::mutex> lock(mutex_);
                frame_ = {};
                uploaded_serial_ = 0;
            }

            finished_.store(false);
            running_.store(true);
            try
            {
                thread_ = std::thread(&video_decoder::decode, this, path);
            }
            catch (...)
            {
                // Thread creation failure must not escape into the render
                // thread (terminate -> abort). thread_ was joined by stop()
                // above, so the assignment itself cannot terminate on a
                // joinable thread; this guards resource-exhaustion throws.
                running_.store(false);
                finished_.store(true);
                return false;
            }
            return true;
        }

        void stop()
        {
            running_.store(false);
            if (thread_.joinable())
                thread_.join();
        }

        // Called from the render thread only.
        void upload_latest()
        {
            frame_t frame;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (frame_.serial == 0 || frame_.serial == uploaded_serial_ ||
                    frame_.width <= 0 || frame_.height <= 0 || frame_.pixels.empty())
                {
                    return;
                }

                frame = frame_;
                uploaded_serial_ = frame_.serial;
            }

            if (!texture_ || width_ != frame.width || height_ != frame.height)
            {
                release_texture();
                if (!create_texture(frame.width, frame.height))
                    return;
            }

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context_->Map(texture_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;

            const std::size_t row_bytes = static_cast<std::size_t>(frame.width) * 4u;
            for (int y = 0; y < frame.height; ++y)
            {
                std::memcpy(
                    static_cast<unsigned char*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                    frame.pixels.data() + static_cast<std::size_t>(y) * row_bytes,
                    row_bytes);
            }

            context_->Unmap(texture_, 0);
        }

        ID3D11ShaderResourceView* view() const { return view_; }
        int width() const { return width_; }
        int height() const { return height_; }
        bool finished() const { return finished_.load(); }
        bool has_view() const { return view_ != nullptr; }

    private:
        bool create_texture(int width, int height)
        {
            if (!device_ || width <= 0 || height <= 0)
                return false;

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = static_cast<UINT>(width);
            desc.Height = static_cast<UINT>(height);
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

            if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_)) || !texture_)
                return false;

            if (FAILED(device_->CreateShaderResourceView(texture_, nullptr, &view_)))
            {
                release_texture();
                return false;
            }

            width_ = width;
            height_ = height;
            return true;
        }

        void release_texture()
        {
            if (view_)
            {
                view_->Release();
                view_ = nullptr;
            }
            if (texture_)
            {
                texture_->Release();
                texture_ = nullptr;
            }
            width_ = 0;
            height_ = 0;
        }

        void decode(std::string path)
        {
            const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool com_owned = SUCCEEDED(com_result);

            ComPtr<IMFSourceReader> reader;
            ComPtr<IMFAttributes> attributes;
            ComPtr<IMFMediaType> requested;
            ComPtr<IMFMediaType> current;

            auto finish = [&]() {
                reader.Reset();
                requested.Reset();
                current.Reset();
                attributes.Reset();
                if (com_owned)
                    CoUninitialize();
                finished_.store(true);
            };

            // An exception escaping this thread function would call
            // std::terminate -> abort() and kill the overlay. On failure,
            // release the reader/COM state and mark finished instead.
            try
            {
            if (FAILED(MFCreateAttributes(&attributes, 3)))
            {
                finish();
                return;
            }

            attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
            attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);

            const std::wstring wide_path = widen(path);
            if (wide_path.empty() ||
                FAILED(MFCreateSourceReaderFromURL(wide_path.c_str(), attributes.Get(), &reader)) ||
                !reader)
            {
                finish();
                return;
            }

            reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
            reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

            auto configure_type = [&](bool with_size) -> bool {
                requested.Reset();
                if (FAILED(MFCreateMediaType(&requested)))
                    return false;

                requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                requested->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                requested->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                MFSetAttributeRatio(requested.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
                if (with_size)
                    MFSetAttributeSize(requested.Get(), MF_MT_FRAME_SIZE, 1280, 720);

                return SUCCEEDED(reader->SetCurrentMediaType(
                    MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, requested.Get()));
            };

            if (!configure_type(true) && !configure_type(false))
            {
                finish();
                return;
            }

            if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &current)) || !current)
            {
                finish();
                return;
            }

            UINT32 width = 0;
            UINT32 height = 0;
            MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height);
            if (width == 0 || height == 0 || width > 4096 || height > 2160)
            {
                finish();
                return;
            }

            LONG stride = static_cast<LONG>(width) * 4;
            UINT32 raw_stride = 0;
            if (SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &raw_stride)) && raw_stride != 0)
                stride = static_cast<LONG>(raw_stride);

            bool bottom_up = stride < 0;
            std::size_t source_stride = static_cast<std::size_t>(stride < 0 ? -stride : stride);

            const auto start_time = steady_clock_t::now();
            LONGLONG first_timestamp = -1;

            while (running_.load())
            {
                DWORD flags = 0;
                LONGLONG timestamp = 0;
                ComPtr<IMFSample> sample;
                const HRESULT read_result = reader->ReadSample(
                    MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                    0,
                    nullptr,
                    &flags,
                    &timestamp,
                    &sample);

                if (FAILED(read_result) || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
                    break;

                if (!running_.load())
                    break;

                if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
                {
                    current.Reset();
                    if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &current)) && current)
                    {
                        UINT32 new_width = 0;
                        UINT32 new_height = 0;
                        MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &new_width, &new_height);
                        if (new_width > 0 && new_height > 0 && new_width <= 4096 && new_height <= 2160)
                        {
                            width = new_width;
                            height = new_height;
                            raw_stride = 0;
                            stride = static_cast<LONG>(width) * 4;
                            if (SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &raw_stride)) && raw_stride != 0)
                                stride = static_cast<LONG>(raw_stride);
                            bottom_up = stride < 0;
                            source_stride = static_cast<std::size_t>(stride < 0 ? -stride : stride);
                        }
                    }
                }

                if (!sample)
                    continue;

                if (timestamp >= 0)
                {
                    if (first_timestamp < 0)
                        first_timestamp = timestamp;

                    const auto target = start_time + std::chrono::microseconds((timestamp - first_timestamp) / 10);
                    std::this_thread::sleep_until(target);
                    if (!running_.load())
                        break;
                }

                ComPtr<IMFMediaBuffer> buffer;
                if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer)
                    continue;

                BYTE* data = nullptr;
                DWORD max_length = 0;
                if (FAILED(buffer->Lock(&data, &max_length, nullptr)) || !data)
                    continue;

                const std::size_t destination_stride = static_cast<std::size_t>(width) * 4u;
                const std::size_t total_size = destination_stride * static_cast<std::size_t>(height);
                std::vector<unsigned char> pixels(total_size);

                for (UINT32 y = 0; y < height; ++y)
                {
                    const UINT32 source_y = bottom_up ? (height - 1u - y) : y;
                    const std::size_t source_offset = static_cast<std::size_t>(source_y) * source_stride;
                    if (source_offset >= max_length)
                        break;

                    const std::size_t copy_size = (std::min)(
                        destination_stride,
                        static_cast<std::size_t>(max_length) - source_offset);

                    unsigned char* destination_row = pixels.data() + static_cast<std::size_t>(y) * destination_stride;
                    std::memcpy(destination_row, data + source_offset, copy_size);

                    // MFVideoFormat_RGB32 leaves the fourth byte undefined. The
                    // ImGui DX11 shader multiplies by texture alpha, so force it
                    // opaque or decoded video can disappear entirely.
                    for (UINT32 x = 0; x < width; ++x)
                        destination_row[x * 4u + 3u] = 255;
                }

                buffer->Unlock();

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    frame_.pixels = std::move(pixels);
                    frame_.width = static_cast<int>(width);
                    frame_.height = static_cast<int>(height);
                    frame_.serial += 1;
                }
            }

            finish();
            }
            catch (...)
            {
                finish();
            }
        }

        ID3D11Device* device_ = nullptr;
        ID3D11DeviceContext* context_ = nullptr;
        std::thread thread_;
        std::atomic<bool> running_{ false };
        std::atomic<bool> finished_{ false };
        std::mutex mutex_;
        frame_t frame_;
        unsigned long long uploaded_serial_ = 0;
        ID3D11Texture2D* texture_ = nullptr;
        ID3D11ShaderResourceView* view_ = nullptr;
        int width_ = 0;
        int height_ = 0;
    };

    struct splash_state_t
    {
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;

        bool initialized = false;
        bool active = false;
        bool closing = false;
        bool procedural = false;
        bool com_initialized = false;
        bool mf_initialized = false;

        std::string folder;
        std::vector<media_item_t> playlist;
        std::vector<media_item_t> items;
        std::size_t item_index = 0;

        steady_clock_t::time_point last_tick{};
        float elapsed = 0.0f;
        float item_elapsed = 0.0f;
        float close_started = 0.0f;
        float playlist_duration = 0.0f;

        ID3D11ShaderResourceView* image_view = nullptr;
        int image_width = 0;
        int image_height = 0;
        std::unique_ptr<video_decoder> video;
    };

    splash_state_t& state()
    {
        static splash_state_t value;
        return value;
    }

    void release_image()
    {
        auto& s = state();
        release_view(s.image_view);
        s.image_width = 0;
        s.image_height = 0;
    }

    void stop_current_media()
    {
        auto& s = state();
        release_image();
        if (s.video)
        {
            s.video->stop();
            s.video.reset();
        }
    }

    float playlist_duration(const std::vector<media_item_t>& items)
    {
        float total = 0.0f;
        for (const auto& item : items)
            total += item.duration;
        return total;
    }

    void begin_item();

    void close_playlist()
    {
        auto& s = state();
        if (s.closing)
            return;

        s.closing = true;
        s.close_started = s.elapsed;
    }

    void finish()
    {
        auto& s = state();
        s.active = false;
        s.closing = false;
        s.elapsed = 0.0f;
        s.item_elapsed = 0.0f;
        s.items.clear();
        s.item_index = 0;
        s.playlist_duration = 0.0f;
        stop_current_media();
    }

    void begin_item()
    {
        auto& s = state();
        release_image();
        if (s.video)
        {
            s.video->stop();
            s.video.reset();
        }

        s.item_elapsed = 0.0f;
        if (s.procedural || s.items.empty())
            return;

        const media_item_t& item = s.items[s.item_index];
        if (item.video)
        {
            s.video = std::make_unique<video_decoder>(s.device, s.context);
            s.video->open(item.path);
        }
        else
        {
            s.image_view = create_image_view(s.device, item.path, s.image_width, s.image_height);
            if (!s.image_view)
            {
                // Skip unreadable images after a short beat so the playlist
                // does not stall on a broken file.
                s.item_elapsed = item.duration;
            }
        }
    }

    void restart_playlist(bool force)
    {
        auto& s = state();
        if (!s.initialized)
            return;

        if (!force && !external_config::splash_enabled)
        {
            s.active = false;
            return;
        }

        stop_current_media();
        s.active = true;
        s.closing = false;
        s.procedural = false;
        s.elapsed = 0.0f;
        s.item_elapsed = 0.0f;
        s.close_started = 0.0f;
        s.item_index = 0;
        s.last_tick = steady_clock_t::now();

        std::vector<media_item_t> candidates = s.playlist;
        if (!candidates.empty())
        {
            std::random_device device;
            std::mt19937 generator(device());
            std::shuffle(candidates.begin(), candidates.end(), generator);

            if (candidates.size() > static_cast<std::size_t>(k_max_playlist_items))
                candidates.resize(static_cast<std::size_t>(k_max_playlist_items));
        }

        s.items = std::move(candidates);
        s.procedural = s.items.empty();
        s.playlist_duration = s.procedural ? k_procedural_seconds : playlist_duration(s.items);
        if (s.playlist_duration < 1.0f)
            s.playlist_duration = 1.0f;

        begin_item();
    }

    void load_playlist()
    {
        auto& s = state();
        s.playlist.clear();

        s.folder = resolve_path(external_config::splash_folder);
        std::error_code error;
        if (!std::filesystem::exists(s.folder, error))
            std::filesystem::create_directories(s.folder, error);

        if (!std::filesystem::is_directory(s.folder, error))
            return;

        for (const auto& entry : std::filesystem::directory_iterator(s.folder, error))
        {
            if (error)
                break;
            if (!entry.is_regular_file(error))
                continue;

            const std::string extension = lower_extension(entry.path());
            if (!is_image_extension(extension) && !is_video_extension(extension))
                continue;

            media_item_t item;
            item.path = entry.path().string();
            item.video = is_video_extension(extension);
            item.duration = item.video ? k_video_seconds : k_image_seconds;
            s.playlist.push_back(std::move(item));
        }
    }

    void release_all()
    {
        auto& s = state();
        s.active = false;
        stop_current_media();
        s.items.clear();
        s.playlist.clear();
    }

    float splash_alpha()
    {
        auto& s = state();
        if (!s.active)
            return 0.0f;

        float alpha = 1.0f;
        if (s.elapsed < k_fade_in_seconds)
            alpha = s.elapsed / k_fade_in_seconds;

        if (s.closing)
        {
            const float close_progress = (s.elapsed - s.close_started) / k_close_seconds;
            alpha *= std::clamp(1.0f - close_progress, 0.0f, 1.0f);
        }

        return std::clamp(alpha, 0.0f, 1.0f);
    }

    void draw_brand(ImDrawList* draw, const ImVec2& card_min, const ImVec2& card_max, float alpha)
    {
        ImFont* font = ImGui::GetFont();
        const float base = ImGui::GetFontSize();
        const int text_alpha = static_cast<int>(255.0f * alpha);

        const ImVec2 title_pos(card_min.x + 26.0f, card_min.y + 22.0f);
        draw->AddText(font, base * 1.55f, title_pos + ImVec2(1.0f, 2.0f), IM_COL32(0, 0, 0, static_cast<int>(180 * alpha)), "NIGHTFALL");
        draw->AddText(font, base * 1.55f, title_pos, IM_COL32(238, 232, 255, text_alpha), "NIGHTFALL");

        const ImVec2 subtitle_pos(card_min.x + 28.0f, title_pos.y + base * 1.55f + 3.0f);
        draw->AddText(font, base * 0.78f, subtitle_pos, IM_COL32(166, 143, 214, static_cast<int>(220 * alpha)), "EXTERNAL DEEPWOKEN SUITE");

        const ImVec2 pill_pos(card_max.x - 178.0f, card_min.y + 24.0f);
        const ImVec2 pill_max(pill_pos.x + 150.0f, pill_pos.y + 24.0f);
        draw->AddRectFilled(pill_pos, pill_max, IM_COL32(18, 14, 30, static_cast<int>(210 * alpha)), 12.0f);
        draw->AddRect(pill_pos, pill_max, IM_COL32(118, 92, 210, static_cast<int>(150 * alpha)), 12.0f);
        draw->AddCircleFilled(ImVec2(pill_pos.x + 15.0f, pill_pos.y + 12.0f), 3.2f, IM_COL32(93, 230, 164, text_alpha));
        draw->AddText(font, base * 0.74f, ImVec2(pill_pos.x + 25.0f, pill_pos.y + 6.0f), IM_COL32(206, 198, 230, text_alpha), "SERVER-SAFE");

        const float bar_width = (std::min)(280.0f, (card_max.x - card_min.x) * 0.38f);
        const float bar_x = card_min.x + 28.0f;
        const float bar_y = card_max.y - 30.0f;
        draw->AddRectFilled(ImVec2(bar_x, bar_y), ImVec2(bar_x + bar_width, bar_y + 3.0f), IM_COL32(255, 255, 255, static_cast<int>(26 * alpha)), 2.0f);

        auto& s = state();
        float progress = 0.0f;
        if (s.procedural || s.items.empty())
        {
            progress = std::clamp(s.elapsed / (std::max)(s.playlist_duration, 0.1f), 0.0f, 1.0f);
        }
        else
        {
            const std::size_t index = (std::min)(s.item_index, s.items.size() - 1);
            const float item_duration = (std::max)(s.items[index].duration, 0.1f);
            const float item_progress = std::clamp(s.item_elapsed / item_duration, 0.0f, 1.0f);
            progress = std::clamp(
                (static_cast<float>(index) + item_progress) / static_cast<float>(s.items.size()),
                0.0f,
                1.0f);
        }

        draw->AddRectFilled(ImVec2(bar_x, bar_y), ImVec2(bar_x + bar_width * progress, bar_y + 3.0f), IM_COL32(183, 139, 255, text_alpha), 2.0f);

        draw->AddText(font, base * 0.72f, ImVec2(bar_x, bar_y + 9.0f), IM_COL32(150, 143, 176, static_cast<int>(220 * alpha)), "PREPARING OVERLAY");

        const char* skip_text = "ESC / CLICK TO SKIP";
        const ImVec2 skip_size = ImGui::CalcTextSize(skip_text);
        draw->AddText(font, base * 0.72f, ImVec2(card_max.x - skip_size.x - 26.0f, card_max.y - 30.0f), IM_COL32(150, 143, 176, static_cast<int>(180 * alpha)), skip_text);
    }

    void draw_procedural(ImDrawList* draw, const ImVec2& card_min, const ImVec2& card_max, float alpha)
    {
        const int text_alpha = static_cast<int>(255.0f * alpha);
        const ImU32 top = IM_COL32(12, 8, 22, text_alpha);
        const ImU32 bottom = IM_COL32(28, 16, 46, text_alpha);

        draw->AddRectFilledMultiColor(card_min, card_max, top, top, bottom, bottom);

        const float time = static_cast<float>(ImGui::GetTime());
        const ImVec2 center((card_min.x + card_max.x) * 0.5f, (card_min.y + card_max.y) * 0.5f);
        const float radius = (std::min)(card_max.x - card_min.x, card_max.y - card_min.y) * 0.25f;

        for (int i = 0; i < 5; ++i)
        {
            const float phase = time * (0.12f + i * 0.025f) + i * 1.7f;
            const ImVec2 glow(
                center.x + std::cos(phase) * radius * (0.8f + i * 0.12f),
                center.y + std::sin(phase * 0.8f) * radius * 0.45f);
            draw->AddCircleFilled(glow, radius * (0.8f - i * 0.08f), IM_COL32(126, 78, 224, static_cast<int>(18 * alpha)), 48);
        }

        draw->AddCircleFilled(ImVec2(center.x + 2.0f, center.y + 3.0f), radius * 0.9f, IM_COL32(0, 0, 0, static_cast<int>(100 * alpha)), 64);
        draw->AddCircleFilled(center, radius * 0.9f, IM_COL32(196, 164, 255, text_alpha), 64);
        draw->AddCircleFilled(ImVec2(center.x + radius * 0.28f, center.y - radius * 0.08f), radius * 0.82f, bottom, 64);

        ImFont* font = ImGui::GetFont();
        const float base = ImGui::GetFontSize();
        const char* title = "NIGHTFALL";
        const ImVec2 title_size = ImGui::CalcTextSize(title);
        const ImVec2 title_pos(center.x - title_size.x * 0.5f, center.y + radius * 1.12f);
        draw->AddText(font, base * 1.25f, title_pos + ImVec2(1.0f, 2.0f), IM_COL32(0, 0, 0, static_cast<int>(160 * alpha)), title);
        draw->AddText(font, base * 1.25f, title_pos, IM_COL32(240, 234, 255, text_alpha), title);

        const char* subtitle = "SERVER-SAFE EXTERNAL";
        const ImVec2 subtitle_size = ImGui::CalcTextSize(subtitle);
        draw->AddText(font, base * 0.74f, ImVec2(center.x - subtitle_size.x * 0.5f, title_pos.y + base * 1.5f), IM_COL32(164, 142, 214, text_alpha), subtitle);
    }
}

namespace splash
{
    bool initialize(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        auto& s = state();
        if (s.initialized)
            return true;

        s.device = device;
        s.context = context;

        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        s.com_initialized = SUCCEEDED(com_result);
        s.mf_initialized = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));
        s.initialized = true;

        load_playlist();
        restart_playlist(false);
        return true;
    }

    void update()
    {
        auto& s = state();
        if (!s.initialized || !s.active)
            return;

        const auto now = steady_clock_t::now();
        if (s.last_tick.time_since_epoch().count() == 0)
            s.last_tick = now;

        float delta = std::chrono::duration<float>(now - s.last_tick).count();
        s.last_tick = now;
        delta = std::clamp(delta, 0.0f, 0.15f);
        s.elapsed += delta;

        if (s.closing)
        {
            if (s.elapsed - s.close_started >= k_close_seconds)
                finish();
            return;
        }

        static bool escape_was_down = false;
        static bool click_was_down = false;
        const bool escape_down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        const bool click_down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if ((escape_down && !escape_was_down) || (click_down && !click_was_down))
        {
            escape_was_down = escape_down;
            click_was_down = click_down;
            close_playlist();
            return;
        }
        escape_was_down = escape_down;
        click_was_down = click_down;

        s.item_elapsed += delta;

        if (s.video)
            s.video->upload_latest();

        const float current_duration = s.procedural || s.items.empty()
            ? k_procedural_seconds
            : s.items[s.item_index].duration;

        bool advance = s.item_elapsed >= current_duration;
        if (!advance && s.video && s.video->finished())
            advance = true;

        if (!advance)
            return;

        if (s.procedural || s.items.empty())
        {
            close_playlist();
            return;
        }

        ++s.item_index;
        if (s.item_index >= s.items.size())
        {
            close_playlist();
            return;
        }

        begin_item();
    }

    void draw()
    {
        auto& s = state();
        if (!s.initialized || !s.active)
            return;

        const float alpha = splash_alpha();
        if (alpha <= 0.005f)
            return;

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        if (!viewport)
            return;

        const ImVec2 display = viewport->Size;
        if (display.x < 64.0f || display.y < 64.0f)
            return;

        ImDrawList* draw = ImGui::GetForegroundDrawList();
        if (!draw)
            return;

        draw->AddRectFilled(ImVec2(0, 0), display, IM_COL32(4, 3, 10, static_cast<int>(150 * alpha)));

        float card_width = (std::min)(display.x * 0.74f, 1120.0f);
        float card_height = card_width * 9.0f / 16.0f;
        const float max_height = display.y * 0.70f;
        if (card_height > max_height)
        {
            card_height = max_height;
            card_width = card_height * 16.0f / 9.0f;
        }

        const ImVec2 card_min(
            (display.x - card_width) * 0.5f,
            (display.y - card_height) * 0.5f);
        const ImVec2 card_max(card_min.x + card_width, card_min.y + card_height);

        for (int i = 6; i >= 1; --i)
        {
            const float spread = static_cast<float>(i) * 3.2f;
            const int shadow_alpha = static_cast<int>(12.0f * alpha);
            draw->AddRectFilled(
                ImVec2(card_min.x - spread, card_min.y - spread + 5.0f),
                ImVec2(card_max.x + spread, card_max.y + spread + 5.0f),
                IM_COL32(0, 0, 0, shadow_alpha),
                20.0f + spread);
        }

        draw->AddRectFilled(card_min, card_max, IM_COL32(9, 6, 17, static_cast<int>(245 * alpha)), 18.0f);

        ID3D11ShaderResourceView* view = nullptr;
        int media_width = 0;
        int media_height = 0;
        if (s.video && s.video->has_view())
        {
            view = s.video->view();
            media_width = s.video->width();
            media_height = s.video->height();
        }
        else if (s.image_view && s.image_width > 0 && s.image_height > 0)
        {
            view = s.image_view;
            media_width = s.image_width;
            media_height = s.image_height;
        }

        if (view && media_width > 0 && media_height > 0)
        {
            const float media_aspect = static_cast<float>(media_width) / static_cast<float>(media_height);
            const float card_aspect = card_width / card_height;
            ImVec2 uv0(0.0f, 0.0f);
            ImVec2 uv1(1.0f, 1.0f);

            if (media_aspect > card_aspect)
            {
                const float width_fraction = card_aspect / media_aspect;
                uv0.x = (1.0f - width_fraction) * 0.5f;
                uv1.x = 1.0f - uv0.x;
            }
            else if (media_aspect < card_aspect)
            {
                const float height_fraction = media_aspect / card_aspect;
                uv0.y = (1.0f - height_fraction) * 0.5f;
                uv1.y = 1.0f - uv0.y;
            }

            draw->AddImageRounded(
                view,
                card_min,
                card_max,
                uv0,
                uv1,
                IM_COL32(255, 255, 255, static_cast<int>(255 * alpha)),
                18.0f);
        }
        else
        {
            draw_procedural(draw, card_min, card_max, alpha);
        }

        // Readability gradients on top of the media.
        draw->AddRectFilledMultiColor(
            ImVec2(card_min.x, card_min.y),
            ImVec2(card_max.x, card_min.y + card_height * 0.34f),
            IM_COL32(6, 4, 12, static_cast<int>(190 * alpha)),
            IM_COL32(6, 4, 12, static_cast<int>(190 * alpha)),
            IM_COL32(6, 4, 12, 0),
            IM_COL32(6, 4, 12, 0));

        draw->AddRectFilledMultiColor(
            ImVec2(card_min.x, card_max.y - card_height * 0.32f),
            card_max,
            IM_COL32(6, 4, 12, 0),
            IM_COL32(6, 4, 12, 0),
            IM_COL32(6, 4, 12, static_cast<int>(220 * alpha)),
            IM_COL32(6, 4, 12, static_cast<int>(220 * alpha)));

        draw_brand(draw, card_min, card_max, alpha);
        draw->AddRect(card_min, card_max, IM_COL32(102, 76, 170, static_cast<int>(190 * alpha)), 18.0f, 0, 1.0f);
    }

    void replay()
    {
        auto& s = state();
        if (!s.initialized)
            return;

        load_playlist();
        restart_playlist(true);
    }

    void skip()
    {
        auto& s = state();
        if (s.active && !s.closing)
            close_playlist();
    }

    bool active()
    {
        return state().active;
    }

    bool available()
    {
        return state().initialized;
    }

    void open_folder()
    {
        auto& s = state();
        if (s.folder.empty())
            s.folder = resolve_path(external_config::splash_folder);

        std::error_code error;
        if (!std::filesystem::exists(s.folder, error))
            std::filesystem::create_directories(s.folder, error);

        ShellExecuteA(nullptr, "open", s.folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void shutdown()
    {
        auto& s = state();
        if (!s.initialized)
            return;

        release_all();
        s.initialized = false;
        s.device = nullptr;
        s.context = nullptr;

        if (s.mf_initialized)
        {
            MFShutdown();
            s.mf_initialized = false;
        }

        if (s.com_initialized)
        {
            CoUninitialize();
            s.com_initialized = false;
        }
    }
}
