#define NOMINMAX

#include <windows.h>
#include <TlHelp32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "../../source/claudeai/ext/json/json.hpp"

using json = nlohmann::json;

namespace
{
    HANDLE   g_proc = nullptr;
    uint64_t g_base = 0;
    uint64_t g_size = 0;
    bool     g_verbose = false;

    bool read_mem(uint64_t address, void* buffer, size_t size)
    {
        SIZE_T got = 0;
        return ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(address), buffer, size, &got)
            && got == size;
    }

    template <typename T>
    bool rd(uint64_t address, T& out)
    {
        return read_mem(address, &out, sizeof(T));
    }

    template <typename T>
    T rdv(uint64_t address)
    {
        T value{};
        rd(address, value);
        return value;
    }

    bool is_ptr(uint64_t p)
    {
        return p >= 0x10000 && p < 0x00007FFFFFFFFFFFULL && (p % 8) == 0;
    }

    bool in_module(uint64_t p)
    {
        return p >= g_base && p < g_base + g_size;
    }

    std::string read_std_string(uint64_t string_object)
    {
        if (!is_ptr(string_object))
            return {};

        std::int32_t length = rdv<std::int32_t>(string_object + 0x10);
        if (length <= 0 || length > 512)
            return {};

        uint64_t data = length >= 16 ? rdv<uint64_t>(string_object) : string_object;
        if (!is_ptr(data))
            return {};

        std::string text(static_cast<size_t>(length), '\0');
        if (!read_mem(data, text.data(), static_cast<size_t>(length)))
            return {};

        return text;
    }

    struct offsets_t
    {
        // Instance
        uint64_t children_start = 0x70, children_end = 0x08;
        uint64_t class_desc = 0x18, class_name = 0x08;
        uint64_t name_container = 0x68, name = 0x00, parent = 0x60;
        uint64_t instance_this = 0x08;
        // DataModel
        uint64_t dm_workspace = 0x168, dm_game = 0x198, dm_place = 0x1A0;
        uint64_t dm_job = 0x108, dm_place_version = 0x1BC;
        uint64_t dm_game_loaded = 0x5B8, dm_script_context = 0x440;
        // Player
        uint64_t player_local = 0, player_model = 0, player_userid = 0;
        // Workspace
        uint64_t ws_camera = 0x4A0;
        // Humanoid
        uint64_t hum_health = 0, hum_max_health = 0;
        uint64_t hum_state = 0x8A8, hum_state_id = 0x20;
        // BasePart / Primitive
        uint64_t part_primitive = 0, prim_position = 0, prim_size = 0, prim_owner = 0;
        // VisualEngine
        uint64_t ve_dimensions = 0xB10, ve_view = 0x1B0, ve_render_view = 0xC50, ve_fake_dm = 0xAF0;
        // Camera
        uint64_t cam_position = 0xE4, cam_rotation = 0xC0, cam_fov = 0x128;
        // Animation
        uint64_t anim_active = 0x0, anim_track_anim = 0xA0;
        uint64_t anim_time = 0xC0, anim_speed = 0xBC, anim_playing = 0xA40;
        uint64_t anim_id = 0xA8;
        // FakeDataModel
        uint64_t fake_real = 0x1F8;
    };

    uint64_t off(const json& ns, const char* key, uint64_t fallback)
    {
        try
        {
            const auto& root = ns.at("Offsets");
            if (root.contains(key) && root[key].is_number_unsigned())
                return root[key].get<uint64_t>();
            if (root.contains(key) && root[key].is_number_integer())
                return static_cast<uint64_t>(root[key].get<std::int64_t>());
        }
        catch (...) {}
        return fallback;
    }

    uint64_t off_ns(const json& root, const char* ns, const char* key, uint64_t fallback)
    {
        try
        {
            if (root.contains("Offsets") && root["Offsets"].contains(ns)
                && root["Offsets"][ns].contains(key)
                && root["Offsets"][ns][key].is_number())
                return root["Offsets"][ns][key].get<uint64_t>();
        }
        catch (...) {}
        return fallback;
    }

    offsets_t load_offsets(const json& root)
    {
        offsets_t o;
        o.children_start     = off_ns(root, "Instance", "ChildrenStart", o.children_start);
        o.children_end       = off_ns(root, "Instance", "ChildrenEnd", o.children_end);
        o.class_desc         = off_ns(root, "Instance", "ClassDescriptor", o.class_desc);
        o.class_name         = off_ns(root, "Instance", "ClassName", o.class_name);
        o.name_container     = off_ns(root, "Instance", "NameContainer", o.name_container);
        o.name               = off_ns(root, "Instance", "Name", o.name);
        o.parent             = off_ns(root, "Instance", "Parent", o.parent);
        o.instance_this      = off_ns(root, "Instance", "This", o.instance_this);
        o.dm_workspace       = off_ns(root, "DataModel", "Workspace", o.dm_workspace);
        o.dm_game            = off_ns(root, "DataModel", "GameId", o.dm_game);
        o.dm_place           = off_ns(root, "DataModel", "PlaceId", o.dm_place);
        o.dm_job             = off_ns(root, "DataModel", "JobId", o.dm_job);
        o.dm_place_version   = off_ns(root, "DataModel", "PlaceVersion", o.dm_place_version);
        o.dm_game_loaded     = off_ns(root, "DataModel", "GameLoaded", o.dm_game_loaded);
        o.dm_script_context  = off_ns(root, "DataModel", "ScriptContext", o.dm_script_context);
        o.player_local       = off_ns(root, "Player", "LocalPlayer", o.player_local);
        o.player_model       = off_ns(root, "Player", "ModelInstance", o.player_model);
        o.player_userid      = off_ns(root, "Player", "UserId", o.player_userid);
        o.ws_camera          = off_ns(root, "Workspace", "CurrentCamera", o.ws_camera);
        o.hum_health         = off_ns(root, "Humanoid", "Health", o.hum_health);
        o.hum_max_health     = off_ns(root, "Humanoid", "MaxHealth", o.hum_max_health);
        o.hum_state          = off_ns(root, "Humanoid", "HumanoidState", o.hum_state);
        o.hum_state_id       = off_ns(root, "Humanoid", "HumanoidStateID", o.hum_state_id);
        o.part_primitive     = off_ns(root, "BasePart", "Primitive", o.part_primitive);
        o.prim_position      = off_ns(root, "Primitive", "Position", o.prim_position);
        o.prim_size          = off_ns(root, "Primitive", "Size", o.prim_size);
        o.prim_owner         = off_ns(root, "Primitive", "Owner", o.prim_owner);
        o.ve_dimensions      = off_ns(root, "VisualEngine", "Dimensions", o.ve_dimensions);
        o.ve_view            = off_ns(root, "VisualEngine", "ViewMatrix", o.ve_view);
        o.ve_render_view     = off_ns(root, "VisualEngine", "RenderView", o.ve_render_view);
        o.ve_fake_dm         = off_ns(root, "VisualEngine", "FakeDataModel", o.ve_fake_dm);
        o.cam_position       = off_ns(root, "Camera", "Position", o.cam_position);
        o.cam_rotation       = off_ns(root, "Camera", "Rotation", o.cam_rotation);
        o.cam_fov            = off_ns(root, "Camera", "FieldOfView", o.cam_fov);
        o.anim_active        = off_ns(root, "Animator", "ActiveAnimations", o.anim_active);
        o.anim_track_anim    = off_ns(root, "AnimationTrack", "Animation", o.anim_track_anim);
        o.anim_time          = off_ns(root, "AnimationTrack", "TimePosition", o.anim_time);
        o.anim_speed         = off_ns(root, "AnimationTrack", "Speed", o.anim_speed);
        o.anim_playing       = off_ns(root, "AnimationTrack", "IsPlaying", o.anim_playing);
        o.anim_id            = off_ns(root, "Misc", "AnimationId", o.anim_id);
        o.fake_real          = off_ns(root, "FakeDataModel", "RealDataModel", o.fake_real);
        return o;
    }

    // ---------------------------------------------------------------- attach
    DWORD find_pid()
    {
        DWORD pid = 0;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return 0;

        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe))
        {
            do
            {
                if (!_wcsicmp(pe.szExeFile, L"RobloxPlayerBeta.exe"))
                {
                    pid = pe.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return pid;
    }

    bool find_module(DWORD pid)
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE)
            return false;

        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        bool found = false;
        if (Module32FirstW(snap, &me))
        {
            do
            {
                if (!_wcsicmp(me.szModule, L"RobloxPlayerBeta.exe"))
                {
                    g_base = reinterpret_cast<uint64_t>(me.modBaseAddr);
                    g_size = me.modBaseSize;
                    found = true;
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
        return found && g_base && g_size;
    }

    std::string process_image(DWORD pid)
    {
        char path[MAX_PATH]{};
        DWORD size = MAX_PATH;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!p)
            return {};
        std::string out;
        if (QueryFullProcessImageNameA(p, 0, path, &size))
            out = path;
        CloseHandle(p);
        return out;
    }

    std::string client_version_from_path(const std::string& path)
    {
        const std::string marker = "version-";
        size_t pos = path.find(marker);
        if (pos == std::string::npos)
            return {};
        size_t end = path.find_first_of("\\/", pos);
        if (end == std::string::npos)
            end = path.size();
        return path.substr(pos, end - pos);
    }

    // ----------------------------------------------------------- module scan
    struct qword_ref
    {
        uint64_t rva = 0;
        uint64_t value = 0;
    };

    std::vector<qword_ref> collect_module_pointers()
    {
        std::vector<qword_ref> found;
        std::vector<BYTE> buffer;

        uint64_t address = g_base;
        const uint64_t end = g_base + g_size;

        while (address < end)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQueryEx(g_proc, reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) != sizeof(mbi))
                break;

            const uint64_t region_base = reinterpret_cast<uint64_t>(mbi.BaseAddress);
            const uint64_t region_size = mbi.RegionSize;
            const DWORD bad = PAGE_NOACCESS | PAGE_GUARD;

            const bool readable =
                mbi.State == MEM_COMMIT &&
                mbi.AllocationBase == reinterpret_cast<PVOID>(g_base) &&
                (mbi.Protect & bad) == 0;

            if (readable && region_size >= 8 && region_size <= (512ull << 20))
            {
                buffer.resize(static_cast<size_t>(region_size));
                SIZE_T got = 0;
                if (ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(region_base),
                                      buffer.data(), buffer.size(), &got) && got >= 8)
                {
                    for (size_t i = 0; i + 8 <= got; i += 8)
                    {
                        uint64_t value = 0;
                        std::memcpy(&value, buffer.data() + i, 8);
                        if (!is_ptr(value) || in_module(value))
                            continue;
                        found.push_back({ (region_base - g_base) + i, value });
                    }
                }
            }

            address = region_base + region_size;
        }

        return found;
    }

    std::vector<uint64_t> find_class_descriptors(uint64_t vtable)
    {
        std::vector<uint64_t> out;
        std::vector<BYTE> buffer;

        uint64_t address = g_base;
        const uint64_t end = g_base + g_size;

        while (address < end)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQueryEx(g_proc, reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) != sizeof(mbi))
                break;

            const uint64_t region_base = reinterpret_cast<uint64_t>(mbi.BaseAddress);
            const uint64_t region_size = mbi.RegionSize;
            const DWORD bad = PAGE_NOACCESS | PAGE_GUARD;

            const bool readable =
                mbi.State == MEM_COMMIT &&
                mbi.AllocationBase == reinterpret_cast<PVOID>(g_base) &&
                (mbi.Protect & bad) == 0;

            if (readable && region_size >= 8 && region_size <= (512ull << 20))
            {
                buffer.resize(static_cast<size_t>(region_size));
                SIZE_T got = 0;
                if (ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(region_base),
                                      buffer.data(), buffer.size(), &got) && got >= 8)
                {
                    for (size_t i = 0; i + 8 <= got; i += 8)
                    {
                        uint64_t value = 0;
                        std::memcpy(&value, buffer.data() + i, 8);
                        if (value == vtable)
                            out.push_back(region_base + i);
                    }
                }
            }

            address = region_base + region_size;
        }

        return out;
    }

    // ------------------------------------------------------------- instance
    std::string class_name(uint64_t instance, const offsets_t& o)
    {
        uint64_t descriptor = rdv<uint64_t>(instance + o.class_desc);
        if (!is_ptr(descriptor))
            return {};

        uint64_t name = rdv<uint64_t>(descriptor + o.class_name);
        if (!is_ptr(name))
            return {};

        return read_std_string(name);
    }

    std::string instance_name(uint64_t instance, const offsets_t& o)
    {
        uint64_t container = rdv<uint64_t>(instance + o.name_container);
        if (!is_ptr(container))
            return {};

        return read_std_string(container + o.name);
    }

    std::vector<uint64_t> children(uint64_t instance, const offsets_t& o)
    {
        std::vector<uint64_t> out;
        uint64_t holder = rdv<uint64_t>(instance + o.children_start);
        if (!is_ptr(holder))
            return out;

        uint64_t start = rdv<uint64_t>(holder);
        uint64_t stop = rdv<uint64_t>(holder + o.children_end);
        if (!is_ptr(start) || !is_ptr(stop) || stop <= start)
            return out;

        const uint64_t bytes = stop - start;
        if (bytes == 0 || bytes > 10000ull * 16ull || (bytes % 16) != 0)
            return out;

        for (uint64_t p = start; p < stop; p += 16)
        {
            uint64_t child = rdv<uint64_t>(p);
            if (is_ptr(child))
                out.push_back(child);
        }
        return out;
    }

    uint64_t child_by_class(uint64_t parent, const std::string& wanted, const offsets_t& o)
    {
        for (uint64_t child : children(parent, o))
        {
            if (class_name(child, o) == wanted)
                return child;
        }
        return 0;
    }

    uint64_t child_by_name(uint64_t parent, const std::string& wanted, const offsets_t& o)
    {
        for (uint64_t child : children(parent, o))
        {
            if (instance_name(child, o) == wanted)
                return child;
        }
        return 0;
    }

    // Player.ModelInstance can shift between client versions just like
    // Workspace.CurrentCamera. The character is a child of Workspace named
    // after the player, so when the stored slot is stale, look for a Model
    // with a Humanoid that the Player object points at and adopt that slot.
    uint64_t heal_player_model(uint64_t local_player, uint64_t ws, offsets_t& o, bool& ok)
    {
        ok = false;
        if (!local_player || !ws)
            return 0;

        const std::string player_name = instance_name(local_player, o);
        const uint64_t player_user_id = rdv<uint64_t>(local_player + o.player_userid);
        if (g_verbose)
        {
            std::printf("    local player '%s' userid %llu, stored ModelInstance 0x%llx\n",
                player_name.c_str(),
                static_cast<unsigned long long>(player_user_id),
                static_cast<unsigned long long>(o.player_model));
        }

        for (uint64_t child : children(ws, o))
        {
            if (class_name(child, o) != "Model")
                continue;
            if (!player_name.empty() && instance_name(child, o) != player_name)
                continue;
            if (!child_by_class(child, "Humanoid", o) || !child_by_name(child, "HumanoidRootPart", o))
                continue;

            // Prefer the slot closest to the stored one; the Player object
            // holds a few back-references to its character.
            uintptr_t best = 0;
            uintptr_t best_distance = ~static_cast<uintptr_t>(0);
            for (uintptr_t off = 0; off <= 0x2000; off += 8)
            {
                if (rdv<uint64_t>(local_player + off) != child)
                    continue;

                const uintptr_t distance = off > o.player_model ? off - o.player_model : o.player_model - off;
                if (distance < best_distance)
                {
                    best = off;
                    best_distance = distance;
                }
            }

            if (!best)
                continue;

            if (best != o.player_model)
            {
                std::printf("[+] auto-rebased Player.ModelInstance 0x%llx -> 0x%llx\n",
                    static_cast<unsigned long long>(o.player_model),
                    static_cast<unsigned long long>(best));
                o.player_model = best;
            }

            ok = true;
            return child;
        }

        return 0;
    }

    // ---------------------------------------------------------------- probe
    // Read-only world view used while a character is live. It never writes and
    // never sends input; it only prints what the external SDK can already see.
    float distance3(const float a[3], const float b[3])
    {
        const float dx = a[0] - b[0];
        const float dy = a[1] - b[1];
        const float dz = a[2] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    bool instance_position(uint64_t instance, const offsets_t& o, float (&out)[3])
    {
        const uint64_t hrp = child_by_name(instance, "HumanoidRootPart", o);
        const uint64_t primitive = hrp ? rdv<uint64_t>(hrp + o.part_primitive) : 0;
        if (!is_ptr(primitive))
            return false;
        float tmp[3]{};
        if (!rd(primitive + o.prim_position, tmp))
            return false;
        out[0] = tmp[0];
        out[1] = tmp[1];
        out[2] = tmp[2];
        return true;
    }

    // Works for characters (via HumanoidRootPart) and for loose BaseParts such as
    // thrown projectiles and destructibles, which carry the primitive themselves.
    bool instance_position_any(uint64_t instance, const offsets_t& o, float (&out)[3])
    {
        if (instance_position(instance, o, out))
            return true;

        const uint64_t primitive = rdv<uint64_t>(instance + o.part_primitive);
        if (!is_ptr(primitive))
            return false;
        float size[3]{};
        if (!rd(primitive + o.prim_size, size))
            return false;
        if (!std::isfinite(size[0]) || size[0] <= 0.f || size[0] >= 5000.f)
            return false;
        float tmp[3]{};
        if (!rd(primitive + o.prim_position, tmp))
            return false;
        out[0] = tmp[0];
        out[1] = tmp[1];
        out[2] = tmp[2];
        return true;
    }

    void print_position(const char* label, const float p[3])
    {
        std::printf("%s%.1f, %.1f, %.1f", label, p[0], p[1], p[2]);
    }

    void hexdump(uint64_t address, std::size_t bytes)
    {
        if (!is_ptr(address))
            return;
        std::vector<unsigned char> buffer(bytes, 0);
        SIZE_T got = 0;
        if (!ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(address),
                               buffer.data(), bytes, &got) || got == 0)
            return;

        for (std::size_t i = 0; i < got; i += 16)
        {
            std::printf("    %04llx:", static_cast<unsigned long long>(i));
            for (std::size_t j = 0; j < 16; ++j)
            {
                if (i + j < got)
                    std::printf(" %02x", buffer[i + j]);
                else
                    std::printf("   ");
            }
            std::printf("  ");
            for (std::size_t j = 0; j < 16 && i + j < got; ++j)
            {
                const unsigned char c = buffer[i + j];
                std::printf("%c", (c >= 0x20 && c <= 0x7e) ? c : '.');
            }
            std::printf("\n");
        }
    }

    void print_ascii_runs(uint64_t address, std::size_t bytes)
    {
        if (!is_ptr(address))
            return;
        std::vector<unsigned char> buffer(bytes, 0);
        SIZE_T got = 0;
        if (!ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(address),
                               buffer.data(), bytes, &got) || got == 0)
            return;

        std::string run;
        for (std::size_t i = 0; i <= got; ++i)
        {
            const unsigned char c = i < got ? buffer[i] : 0;
            if (c >= 0x20 && c <= 0x7e)
            {
                run.push_back(static_cast<char>(c));
            }
            else
            {
                if (run.size() >= 6)
                    std::printf("[anim]     ascii %.4llx '%s'\n",
                        static_cast<unsigned long long>(i - run.size()), run.c_str());
                run.clear();
            }
        }
    }


    void probe_descriptor(uint64_t instance, const char* label, const offsets_t& o)
    {
        const uint64_t desc = instance ? rdv<uint64_t>(instance + o.class_desc) : 0;
        std::printf("[desc] %-18s instance 0x%llx descriptor 0x%llx class '%s'\n", label,
            static_cast<unsigned long long>(instance),
            static_cast<unsigned long long>(desc),
            instance ? class_name(instance, o).c_str() : "");
        if (!is_ptr(desc))
            return;

        std::printf("[desc]   words:");
        for (int i = 0; i < 16; ++i)
        {
            const uint64_t word = rdv<uint64_t>(desc + i * 8);
            std::printf(" 0x%llx", static_cast<unsigned long long>(word));
            if (is_ptr(word))
            {
                const std::string text = read_std_string(word);
                if (!text.empty() && text.size() < 48)
                {
                    bool printable = true;
                    for (char c : text)
                        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e)
                            printable = false;
                    if (printable)
                        std::printf("(%s)", text.c_str());
                }
            }
        }
        std::printf("\n");

        const uint64_t members = rdv<uint64_t>(desc + 0x40);
        const uint64_t member_count = rdv<uint64_t>(desc + 0x48);
        std::printf("[desc]   members 0x%llx count %llu\n",
            static_cast<unsigned long long>(members),
            static_cast<unsigned long long>(member_count));
        hexdump(desc, 0x80);
        if (is_ptr(members))
        {
            hexdump(members, 0x100);
            for (int i = 0; i < 4; ++i)
            {
                const uint64_t md = rdv<uint64_t>(members + i * 16);
                if (!is_ptr(md))
                    continue;
                std::printf("[desc]   member[%d] 0x%llx\n", i,
                    static_cast<unsigned long long>(md));
                hexdump(md, 0x80);
            }
        }

        auto identifier = [](const std::string& s)
        {
            if (s.size() < 3 || s.size() > 40)
                return false;
            for (char c : s)
            {
                const unsigned char u = static_cast<unsigned char>(c);
                if (!(std::isalnum(u) || c == '_' || c == ' '))
                    return false;
            }
            return true;
        };

        if (is_ptr(members))
        {
            int named = 0;
            for (uint64_t i = 0; i < member_count && i < 200; ++i)
            {
                const uint64_t md = rdv<uint64_t>(members + i * 16);
                if (!is_ptr(md))
                    continue;

                std::string name;
                for (uint64_t name_off : { 0x08ull, 0x10ull, 0x28ull, 0x30ull })
                {
                    std::string candidate = read_std_string(rdv<uint64_t>(md + name_off));
                    if (!candidate.empty() && identifier(candidate))
                    {
                        name = candidate;
                        break;
                    }
                    candidate = read_std_string(md + name_off);
                    if (!candidate.empty() && identifier(candidate))
                    {
                        name = candidate;
                        break;
                    }
                }
                if (name.empty())
                    continue;

                std::printf("[desc]   member[%llu] '%s' words",
                    static_cast<unsigned long long>(i), name.c_str());
                for (uint64_t w : { 0x08ull, 0x10ull, 0x18ull, 0x1cull, 0x20ull, 0x24ull, 0x28ull, 0x30ull })
                    std::printf(" +%02llx=0x%llx", static_cast<unsigned long long>(w),
                        static_cast<unsigned long long>(rdv<uint64_t>(md + w)));
                std::printf("\n");

                if (name == "Health" || name == "MaxHealth" || name == "WalkSpeed"
                    || name == "AutoJumpEnabled" || name == "HumanoidRootPart")
                {
                    std::printf("[desc]     full member '%s' 0x%llx:\n", name.c_str(),
                        static_cast<unsigned long long>(md));
                    hexdump(md, 0x100);
                    const uint64_t target = rdv<uint64_t>(md + 0x28);
                    std::printf("[desc]     +0x28 target 0x%llx:\n",
                        static_cast<unsigned long long>(target));
                    hexdump(target, 0x80);
                }
                if (++named >= 200)
                    break;
            }
        }

        int hits = 0;
        for (uint64_t off = 0; off + 8 <= 0x200 && hits < 400; off += 8)
        {
            const uint64_t p = rdv<uint64_t>(desc + off);
            if (!is_ptr(p))
                continue;

            for (uint64_t inner = 0; inner + 8 <= 0x100 && hits < 400; inner += 8)
            {
                const uint64_t q = rdv<uint64_t>(p + inner);
                if (!is_ptr(q))
                    continue;
                const std::string text = read_std_string(q);
                if (!identifier(text))
                    continue;

                const long long prev = rdv<std::int64_t>(p + inner - 8);
                const long long next = rdv<std::int64_t>(p + inner + 8);
                std::printf("[desc]   desc+0x%03llx -> 0x%llx +0x%02llx '%s' prev=%lld next=%lld\n",
                    static_cast<unsigned long long>(off),
                    static_cast<unsigned long long>(p),
                    static_cast<unsigned long long>(inner),
                    text.c_str(), prev, next);
                ++hits;
            }
        }
    }


    std::string first_asset_id(uint64_t address, std::size_t bytes)
    {
        if (!is_ptr(address))
            return {};
        std::vector<unsigned char> buffer(bytes, 0);
        SIZE_T got = 0;
        if (!ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(address),
                               buffer.data(), bytes, &got) || got == 0)
            return {};

        static const std::string marker = "rbxassetid://";
        std::string text;
        for (std::size_t i = 0; i < got; ++i)
        {
            const unsigned char c = buffer[i];
            if (c >= 0x20 && c <= 0x7e)
                text.push_back(static_cast<char>(c));
            else
                text.push_back('\n');
        }

        const std::size_t pos = text.find(marker);
        if (pos == std::string::npos)
            return {};
        std::size_t end = pos + marker.size();
        while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])))
            ++end;
        return text.substr(pos, end - pos);
    }

    // Best-effort extraction of an Animation's asset id. Builds store it either
    // inline as a std::string, behind a pointer, or as raw content further into
    // the object, so try each representation.
    std::string animation_asset_id(uint64_t animation, const offsets_t& o)
    {
        if (!is_ptr(animation))
            return {};

        static const std::string marker = "rbxassetid://";
        auto clean = [&](std::string s) -> std::string
        {
            if (s.find(marker) == std::string::npos)
                return {};
            const std::size_t pos = s.find(marker);
            std::size_t end = pos + marker.size();
            while (end < s.size() && std::isdigit(static_cast<unsigned char>(s[end])))
                ++end;
            return s.substr(pos, end - pos);
        };

        std::string direct = clean(read_std_string(animation + o.anim_id));
        if (!direct.empty())
            return direct;

        const uint64_t str_ptr = rdv<uint64_t>(animation + o.anim_id);
        if (is_ptr(str_ptr))
        {
            std::string indirect = clean(read_std_string(str_ptr));
            if (!indirect.empty())
                return indirect;
        }

        return first_asset_id(animation, 0x1000);
    }


    struct anim_descriptors_t
    {
        uint64_t track = 0;
        uint64_t animator = 0;
        uint64_t animation = 0;
    };

    anim_descriptors_t& anim_descriptors(uint64_t humanoid_desc)
    {
        static anim_descriptors_t cached{};
        if (cached.track || !is_ptr(humanoid_desc))
            return cached;

        const uint64_t vtable = rdv<uint64_t>(humanoid_desc);
        if (!is_ptr(vtable))
            return cached;

        for (uint64_t desc : find_class_descriptors(vtable))
        {
            const std::string name = read_std_string(rdv<uint64_t>(desc + 8));
            if (name == "AnimationTrack")
                cached.track = desc;
            else if (name == "Animator")
                cached.animator = desc;
            else if (name == "Animation")
                cached.animation = desc;
        }
        std::printf("[refl] descriptors: AnimationTrack 0x%llx Animator 0x%llx Animation 0x%llx\n",
            static_cast<unsigned long long>(cached.track),
            static_cast<unsigned long long>(cached.animator),
            static_cast<unsigned long long>(cached.animation));
        return cached;
    }

    bool read_block(uint64_t address, std::size_t bytes, std::vector<unsigned char>& out)
    {
        out.assign(bytes, 0);
        if (!is_ptr(address))
            return false;
        SIZE_T got = 0;
        if (!ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(address),
                               out.data(), bytes, &got) || got < 8)
            return false;
        out.resize(got);
        return true;
    }


    void probe_animation_reflection(uint64_t model, const offsets_t& o)
    {
        const uint64_t humanoid = model ? child_by_class(model, "Humanoid", o) : 0;
        const uint64_t animator = humanoid ? child_by_class(humanoid, "Animator", o) : 0;
        const uint64_t humanoid_desc = humanoid ? rdv<uint64_t>(humanoid + o.class_desc) : 0;
        const uint64_t vtable = humanoid_desc ? rdv<uint64_t>(humanoid_desc) : 0;
        std::printf("[refl] humanoid 0x%llx animator 0x%llx desc 0x%llx vtable 0x%llx\n",
            static_cast<unsigned long long>(humanoid),
            static_cast<unsigned long long>(animator),
            static_cast<unsigned long long>(humanoid_desc),
            static_cast<unsigned long long>(vtable));
        if (!is_ptr(vtable))
            return;

        const anim_descriptors_t& descs = anim_descriptors(humanoid_desc);
        const uint64_t track_desc = descs.track;
        if (!is_ptr(track_desc) || !is_ptr(animator))
            return;

        auto is_track = [&](uint64_t p)
        {
            return is_ptr(p) && rdv<uint64_t>(p + o.class_desc) == track_desc;
        };

        std::unordered_map<std::uint64_t, char> seen;
        auto report = [&](uint64_t track, const char* where)
        {
            if (!is_track(track) || seen.find(track) != seen.end())
                return;
            seen.emplace(track, 1);

            const uint64_t animation = rdv<uint64_t>(track + o.anim_track_anim);
            const float time = rdv<float>(track + o.anim_time);
            const float speed = rdv<float>(track + o.anim_speed);
            const unsigned char playing = rdv<unsigned char>(track + o.anim_playing);
            const std::string id = first_asset_id(animation, 0x400);

            std::printf("[refl]   %s track 0x%llx t=%.3f speed=%.2f playing=%u anim 0x%llx id '%s'\n",
                where, static_cast<unsigned long long>(track), time, speed,
                static_cast<unsigned>(playing),
                static_cast<unsigned long long>(animation), id.c_str());
            print_ascii_runs(animation, 0x180);
        };

        // Locate active AnimationTrack instances by structural scan. For every
        // pointer-sized field in the Animator, inspect the pointed-to block for
        // AnimationTrack instances and report the exact field -> block offsets.
        auto dump_track = [&](uint64_t track, uint64_t off, uint64_t inner)
        {
            const uint64_t animation = rdv<uint64_t>(track + o.anim_track_anim);
            const float time = rdv<float>(track + o.anim_time);
            const float speed = rdv<float>(track + o.anim_speed);
            const std::string id = animation_asset_id(animation, o);
            std::printf("[refl]   animator+0x%llx -> +0x%llx track 0x%llx t=%.3f speed=%.2f anim 0x%llx id '%s'\n",
                static_cast<unsigned long long>(off),
                static_cast<unsigned long long>(inner),
                static_cast<unsigned long long>(track), time, speed,
                static_cast<unsigned long long>(animation), id.c_str());
        };

        for (uint64_t off = 0; off < 0x1400 && seen.size() < 16; off += 8)
        {
            const uint64_t container = rdv<uint64_t>(animator + off);
            if (!is_ptr(container) || in_module(container))
                continue;

            for (uint64_t inner = 0; inner < 0x1000 && seen.size() < 16; inner += 8)
            {
                const uint64_t candidate = rdv<uint64_t>(container + inner);
                if (!is_track(candidate) || seen.find(candidate) != seen.end())
                    continue;
                seen.emplace(candidate, 1);
                dump_track(candidate, off, inner);
            }
        }

        for (uint64_t off = 0; off < 0x1400 && seen.size() < 16; off += 8)
        {
            const uint64_t candidate = rdv<uint64_t>(animator + off);
            if (!is_track(candidate) || seen.find(candidate) != seen.end())
                continue;
            seen.emplace(candidate, 1);
            dump_track(candidate, off, 0xFFFFFFFFull);
        }

        if (seen.empty())
            std::printf("[refl]   no AnimationTrack instances found near animator\n");
    }


    void probe_animator(uint64_t character, const char* label, const offsets_t& o)
    {
        const uint64_t humanoid = character ? child_by_class(character, "Humanoid", o) : 0;
        const uint64_t animator = humanoid ? child_by_class(humanoid, "Animator", o) : 0;
        std::printf("[anim] %-20s humanoid 0x%llx animator 0x%llx\n", label,
            static_cast<unsigned long long>(humanoid),
            static_cast<unsigned long long>(animator));
        if (!animator)
            return;

        const uint64_t holder = rdv<uint64_t>(animator + o.anim_active);
        std::printf("[anim]   ActiveAnimations@0x%llx -> 0x%llx\n",
            static_cast<unsigned long long>(animator + o.anim_active),
            static_cast<unsigned long long>(holder));
        if (!is_ptr(holder))
            return;

        std::printf("[anim]   holder words:");
        for (int i = 0; i < 12; ++i)
        {
            const uint64_t word = rdv<uint64_t>(holder + i * 8);
            std::printf(" 0x%llx", static_cast<unsigned long long>(word));
            if (is_ptr(word))
            {
                const std::string cls = class_name(word, o);
                if (!cls.empty())
                    std::printf("(%s)", cls.c_str());
            }
        }
        std::printf("\n");
        print_ascii_runs(holder, 0x300);

        // ActiveAnimations is not a plain vector in this build. Scan the region
        // for pointers to AnimationTrack / Animation objects instead.
        int found_tracks = 0;
        for (uint64_t off = 0; off < 0x400; off += 8)
        {
            const uint64_t candidate = rdv<uint64_t>(holder + off);
            if (!is_ptr(candidate))
                continue;
            const std::string cls = class_name(candidate, o);
            if (cls != "AnimationTrack" && cls != "Animation")
                continue;

            std::printf("[anim]   +0x%03llx %s 0x%llx",
                static_cast<unsigned long long>(off), cls.c_str(),
                static_cast<unsigned long long>(candidate));
            if (cls == "AnimationTrack")
            {
                const uint64_t animation = rdv<uint64_t>(candidate + o.anim_track_anim);
                const float time = rdv<float>(candidate + o.anim_time);
                std::printf(" t=%.3f anim 0x%llx", time,
                    static_cast<unsigned long long>(animation));
            }
            std::printf("\n");
            if (++found_tracks >= 16)
                break;
        }
        if (!found_tracks)
            std::printf("[anim]   no AnimationTrack pointers in holder region\n");

        // Locate the active track list: a vector of pointers to AnimationTrack
        // whose +Animation points at an "Animation" instance.
        auto looks_like_track = [&](uint64_t track, uint64_t* animation_out) -> bool
        {
            if (!is_ptr(track))
                return false;
            const uint64_t animation = rdv<uint64_t>(track + o.anim_track_anim);
            if (!is_ptr(animation))
                return false;
            if (class_name(animation, o) != "Animation")
                return false;
            const float t = rdv<float>(track + o.anim_time);
            if (!std::isfinite(t) || t < 0.f || t > 10000.f)
                return false;
            if (animation_out)
                *animation_out = animation;
            return true;
        };

        auto try_vector = [&](uint64_t base, uint64_t where, const char* kind)
        {
            const uint64_t start = rdv<uint64_t>(base);
            const uint64_t stop = rdv<uint64_t>(base + 8);
            const uint64_t end = rdv<uint64_t>(base + 16);
            if (!is_ptr(start) || !is_ptr(stop) || stop < start)
                return false;
            const uint64_t bytes = stop - start;
            if (bytes == 0 || bytes > 0x4000 || (bytes % 8) != 0)
                return false;

            uint64_t animation = 0;
            if (!looks_like_track(rdv<uint64_t>(start), &animation))
                return false;

            std::printf("[anim]   LIST %s at 0x%llx -> %llu tracks (start 0x%llx end 0x%llx)\n",
                kind, static_cast<unsigned long long>(where),
                static_cast<unsigned long long>(bytes / 8),
                static_cast<unsigned long long>(start),
                static_cast<unsigned long long>(end));

            const std::size_t count = static_cast<std::size_t>(bytes / 8);
            for (std::size_t i = 0; i < count && i < 8; ++i)
            {
                const uint64_t track = rdv<uint64_t>(start + i * 8);
                if (!looks_like_track(track, &animation))
                    continue;
                std::printf("[anim]     [%zu] track 0x%llx t=%.3f speed=%.2f anim 0x%llx id '%s'\n",
                    i, static_cast<unsigned long long>(track),
                    rdv<float>(track + o.anim_time),
                    rdv<float>(track + o.anim_speed),
                    static_cast<unsigned long long>(animation),
                    read_std_string(animation + o.anim_id).c_str());
            }
            return true;
        };

        int lists = 0;
        for (uint64_t off = 0; off + 24 <= 0x1400; off += 8)
        {
            if (try_vector(animator + off, animator + off, "inline") && ++lists >= 4)
                break;
            const uint64_t ptr = rdv<uint64_t>(animator + off);
            if (is_ptr(ptr) && try_vector(ptr, animator + off, "pointer") && ++lists >= 4)
                break;
        }
        if (!lists)
            std::printf("[anim]   no inline/pointer track list found in animator\n");

        const uint64_t start = rdv<uint64_t>(holder);
        const uint64_t stop = rdv<uint64_t>(holder + 8);
        std::printf("[anim]   start 0x%llx stop 0x%llx diff 0x%llx\n",
            static_cast<unsigned long long>(start),
            static_cast<unsigned long long>(stop),
            static_cast<unsigned long long>(stop > start ? stop - start : 0));

        if (!is_ptr(start) || !is_ptr(stop) || stop <= start || (stop - start) > 0x4000
            || ((stop - start) % 8) != 0)
            return;

        const std::size_t count = static_cast<std::size_t>((stop - start) / 8);
        for (std::size_t i = 0; i < count && i < 12; ++i)
        {
            const uint64_t track = rdv<uint64_t>(start + i * 8);
            if (!is_ptr(track))
                continue;

            const uint64_t animation = rdv<uint64_t>(track + o.anim_track_anim);
            const float time = rdv<float>(track + o.anim_time);
            const float speed = rdv<float>(track + o.anim_speed);
            const unsigned char playing = rdv<unsigned char>(track + o.anim_playing);

            std::printf("[anim]   track 0x%llx anim 0x%llx t=%.3f speed=%.2f playing=%u",
                static_cast<unsigned long long>(track),
                static_cast<unsigned long long>(animation),
                time, speed, static_cast<unsigned>(playing));

            if (is_ptr(animation))
            {
                std::string id = read_std_string(animation + o.anim_id);
                if (id.empty())
                {
                    const uint64_t str_ptr = rdv<uint64_t>(animation + o.anim_id);
                    if (is_ptr(str_ptr))
                        id = read_std_string(str_ptr);
                }
                if (!id.empty())
                    std::printf(" id '%s'", id.c_str());
            }
            std::printf("\n");
        }
    }

    void probe_world(uint64_t datamodel, uint64_t ws, uint64_t players,
                     uint64_t local_player, uint64_t model, const offsets_t& o)
    {
        if (!ws)
        {
            std::printf("[!] probe: no Workspace.\n");
            return;
        }

        const uint64_t game_id = rdv<uint64_t>(datamodel + o.dm_game);
        const uint64_t place_id = rdv<uint64_t>(datamodel + o.dm_place);
        std::printf("\n=== NIGHTFALL probe ===\n");
        std::printf("[world] datamodel '%s' game %llu place %llu\n",
            instance_name(datamodel, o).c_str(),
            static_cast<unsigned long long>(game_id),
            static_cast<unsigned long long>(place_id));

        float local_pos[3]{};
        bool local_pos_ok = false;
        if (model)
        {
            local_pos_ok = instance_position(model, o, local_pos);
            const uint64_t humanoid = child_by_class(model, "Humanoid", o);
            float health = 0.f, max_health = 0.f;
            unsigned state = 0;
            if (humanoid)
            {
                health = rdv<float>(humanoid + o.hum_health);
                max_health = rdv<float>(humanoid + o.hum_max_health);
                const uint64_t state_ptr = rdv<uint64_t>(humanoid + o.hum_state);
                if (is_ptr(state_ptr))
                    state = rdv<unsigned short>(state_ptr + o.hum_state_id);
            }
            std::printf("[local] '%s' hp %.1f/%.1f state %u",
                instance_name(model, o).c_str(), health, max_health, state);
            if (local_pos_ok)
                print_position(" pos ", local_pos);
            std::printf("\n");
        }
        else
        {
            std::printf("[local] no character model\n");
        }

        if (players)
        {
            std::printf("[players] %zu\n", children(players, o).size());
            int shown = 0;
            for (uint64_t player : children(players, o))
            {
                if (!is_ptr(player) || class_name(player, o) != "Player")
                    continue;
                const uint64_t user_id = rdv<uint64_t>(player + o.player_userid);
                uint64_t pmodel = rdv<uint64_t>(player + o.player_model);
                float pos[3]{};
                const bool pos_ok = is_ptr(pmodel) && instance_position(pmodel, o, pos);
                std::printf("  %-24s user %-12llu model 0x%llx",
                    instance_name(player, o).c_str(),
                    static_cast<unsigned long long>(user_id),
                    static_cast<unsigned long long>(pmodel));
                if (pos_ok)
                    print_position(" pos ", pos);
                std::printf("\n");
                if (++shown >= 40)
                {
                    std::printf("  ...\n");
                    break;
                }
            }
        }

        const std::vector<uint64_t> top = children(ws, o);
        std::printf("[workspace] %zu top-level children\n", top.size());
        int shown_top = 0;
        for (uint64_t child : top)
        {
            if (!is_ptr(child))
                continue;
            const std::string cls = class_name(child, o);
            if (cls == "Attachment")
                continue;
            std::printf("  %-40s [%s]\n", instance_name(child, o).c_str(), cls.c_str());
            if (++shown_top >= 400)
            {
                std::printf("  ...\n");
                break;
            }
        }

        struct nearby_t
        {
            std::string name;
            std::string cls;
            float distance = 0.f;
            float health = 0.f;
            float max_health = 0.f;
            bool has_humanoid = false;
            bool pos_ok = false;
            float pos[3]{};
        };

        auto scan_container = [&](const char* name, bool list_effects)
        {
            const uint64_t container = child_by_name(ws, name, o);
            if (!container)
                return;
            const std::vector<uint64_t> members = children(container, o);
            std::vector<nearby_t> entities;
            std::vector<nearby_t> effects;

            for (uint64_t member : members)
            {
                if (!is_ptr(member))
                    continue;

                nearby_t entry;
                entry.name = instance_name(member, o);
                entry.cls = class_name(member, o);
                entry.pos_ok = instance_position_any(member, o, entry.pos);
                if (entry.pos_ok && local_pos_ok)
                    entry.distance = distance3(entry.pos, local_pos);

                const uint64_t humanoid = child_by_class(member, "Humanoid", o);
                if (humanoid)
                {
                    entry.has_humanoid = true;
                    entry.health = rdv<float>(humanoid + o.hum_health);
                    entry.max_health = rdv<float>(humanoid + o.hum_max_health);
                }

                if (entry.has_humanoid)
                    entities.push_back(std::move(entry));
                else if (list_effects && !entry.name.empty())
                    effects.push_back(std::move(entry));
            }

            std::sort(entities.begin(), entities.end(), [](const nearby_t& a, const nearby_t& b) {
                return a.distance < b.distance;
            });
            std::sort(effects.begin(), effects.end(), [](const nearby_t& a, const nearby_t& b) {
                return a.distance < b.distance;
            });

            std::printf("[%s] %zu children: %zu humanoids, %zu other\n",
                name, members.size(), entities.size(), effects.size());

            int shown_entities = 0;
            for (const nearby_t& entity : entities)
            {
                std::printf("  %-28s %7.1fm hp %.0f/%.0f",
                    entity.name.c_str(), entity.distance, entity.health, entity.max_health);
                if (entity.pos_ok)
                    print_position(" pos ", entity.pos);
                std::printf("\n");
                if (++shown_entities >= 25)
                {
                    std::printf("  ...\n");
                    break;
                }
            }

            int shown_effects = 0;
            for (const nearby_t& effect : effects)
            {
                std::printf("  other: %-28s [%s] %7.1fm",
                    effect.name.c_str(), effect.cls.c_str(), effect.distance);
                if (effect.pos_ok)
                    print_position(" pos ", effect.pos);
                std::printf("\n");
                if (++shown_effects >= 25)
                {
                    std::printf("  ...\n");
                    break;
                }
            }
        };

        scan_container("Live", true);
        scan_container("Thrown", true);
        scan_container("Destructibles", true);

        // Prefer the local character; otherwise probe any spawned humanoid so
        // animation layout can be recovered even at character select.
        uint64_t probe_model = model;
        if (!is_ptr(probe_model))
        {
            const std::uint64_t live_probe = child_by_name(ws, "Live", o);
            for (std::uint64_t member : (live_probe ? children(live_probe, o) : std::vector<std::uint64_t>{}))
            {
                if (member && child_by_class(member, "Humanoid", o) && is_ptr(member))
                {
                    probe_model = member;
                    break;
                }
            }
        }

        probe_animator(probe_model, probe_model == model ? "local" : "live", o);

        {
            const uint64_t humanoid = probe_model ? child_by_class(probe_model, "Humanoid", o) : 0;
            const uint64_t animator = humanoid ? child_by_class(humanoid, "Animator", o) : 0;
            probe_descriptor(humanoid, "Humanoid", o);
            probe_descriptor(animator, "Animator", o);
            probe_animation_reflection(probe_model, o);
        }

        if (local_pos_ok)
        {
            uint64_t nearest_mob = 0;
            float nearest_distance = 1.0e9f;
            const uint64_t live = child_by_name(ws, "Live", o);
            for (uint64_t member : children(live, o))
            {
                if (!is_ptr(member) || member == model || child_by_class(member, "Humanoid", o) == 0)
                    continue;
                float p[3]{};
                if (!instance_position(member, o, p))
                    continue;
                const float d = distance3(p, local_pos);
                if (d > 0.5f && d < nearest_distance)
                {
                    nearest_distance = d;
                    nearest_mob = member;
                }
            }
            if (nearest_mob)
                probe_animator(nearest_mob, instance_name(nearest_mob, o).c_str(), o);
        }

        std::printf("=== probe end ===\n");
    }

    // ---------------------------------------------------------------- watch
    bool is_rig_child_name(const std::string& lower)
    {
        static const char* kRig[] = {
            "sanity", "breakmeter", "naturalarmor", "passiveagility", "finger",
            "righthand", "controllermanager", "head", "right leg", "left hand",
            "rightlowerarm", "left leg", "stomach", "hull", "uppertorso",
            "leftlowerarm", "rightlowerleg", "humanoid", "rightupperleg",
            "right arm", "rightupperarm", "rightfoot", "leftlowerleg",
            "left arm", "blood", "ether", "water", "bloodpoison", "rootcollider",
            "leftupperarm", "humanoidrootpart", "torso", "lowertorso",
            "humanoidrigdescription", "armor", "tempo", "leftfoot", "leftupperleg",
            "body colors", "shirt", "pants"
        };

        for (const char* name : kRig)
        {
            if (lower == name)
                return true;
        }

        return lower.rfind("asset:", 0) == 0;
    }

    void note_new_children(uint64_t owner, const std::string& owner_name, const offsets_t& o,
                           std::unordered_map<std::uint64_t, char>& seen_child,
                           bool initialized, int elapsed)
    {
        if (!is_ptr(owner))
            return;

        for (std::uint64_t child : children(owner, o))
        {
            if (!is_ptr(child))
                continue;
            if (seen_child.find(child) != seen_child.end())
                continue;
            seen_child.emplace(child, 1);
            if (!initialized)
                continue;

            std::string name = instance_name(child, o);
            if (name.empty())
                continue;

            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (is_rig_child_name(lower))
                continue;

            const std::string cls = class_name(child, o);
            float pos[3]{};
            const bool pos_ok = instance_position_any(child, o, pos);
            std::printf("[%5ds] CHILD owner '%s' -> '%s' [%s]",
                elapsed, owner_name.c_str(), name.c_str(), cls.c_str());
            if (pos_ok)
                print_position(" pos ", pos);
            std::printf("\n");
        }
    }

    // Read-only sampler used while the user plays. Resolves offsets once, then
    // polls the Live folder and reports newly created non-character children
    // (the cue objects Deepwoken replicates during combat) plus local HP.
    void watch_world(uint64_t datamodel, uint64_t ws, uint64_t players,
                     uint64_t local_player, const offsets_t& o, int seconds)
    {
        if (!ws)
        {
            std::printf("[!] watch: no Workspace.\n");
            return;
        }

        std::unordered_map<std::uint64_t, char> seen_live;
        std::unordered_map<std::uint64_t, char> seen_child;
        const auto started = std::chrono::steady_clock::now();
        std::uint64_t last_status = 0;
        bool initialized = false;

        while (true)
        {
            const auto now = std::chrono::steady_clock::now();
            const int elapsed = static_cast<int>(
                std::chrono::duration_cast<std::chrono::seconds>(now - started).count());
            if (elapsed >= seconds)
                break;

            const std::uint64_t live = child_by_name(ws, "Live", o);
            const std::vector<std::uint64_t> members = live ? children(live, o) : std::vector<std::uint64_t>{};

            for (std::uint64_t member : members)
            {
                if (!is_ptr(member))
                    continue;
                if (seen_live.find(member) != seen_live.end())
                    continue;
                seen_live.emplace(member, 1);
                if (!initialized)
                    continue;

                if (child_by_class(member, "Humanoid", o))
                    continue;

                const std::string name = instance_name(member, o);
                if (name.empty())
                    continue;
                const std::string cls = class_name(member, o);
                float pos[3]{};
                const bool pos_ok = instance_position_any(member, o, pos);
                std::printf("[%5ds] CUE '%s' [%s]", elapsed, name.c_str(), cls.c_str());
                if (pos_ok)
                    print_position(" pos ", pos);
                std::printf("\n");
            }

            const std::uint64_t model = local_player ? rdv<std::uint64_t>(local_player + o.player_model) : 0;
            float local_pos[3]{};
            const bool local_ok = is_ptr(model) && instance_position(model, o, local_pos);
            float hp = 0.f, max_hp = 0.f;
            const std::uint64_t humanoid = is_ptr(model) ? child_by_class(model, "Humanoid", o) : 0;
            if (humanoid)
            {
                hp = rdv<float>(humanoid + o.hum_health);
                max_hp = rdv<float>(humanoid + o.hum_max_health);
            }

            // Watch our own rig and nearby characters for newly parented attack
            // effect objects. This is where Deepwoken actually keeps them.
            if (is_ptr(model))
                note_new_children(model, instance_name(model, o), o, seen_child, initialized, elapsed);

            if (local_ok)
            {
                int watched = 0;
                for (std::uint64_t member : members)
                {
                    if (watched >= 8)
                        break;
                    if (!is_ptr(member) || child_by_class(member, "Humanoid", o) == 0)
                        continue;
                    float p[3]{};
                    if (!instance_position(member, o, p))
                        continue;
                    if (distance3(p, local_pos) > 40.f)
                        continue;
                    note_new_children(member, instance_name(member, o), o, seen_child, initialized, elapsed);
                    ++watched;
                }
            }

            initialized = true;

            const std::uint64_t stamp = static_cast<std::uint64_t>(elapsed);
            if (stamp != last_status && (stamp % 2) == 0)
            {
                last_status = stamp;

                int nearby = 0;
                float nearest = 1.0e9f;
                std::string nearest_name;
                float nearest_hp = 0.f, nearest_max_hp = 0.f;
                if (local_ok)
                {
                    for (std::uint64_t member : members)
                    {
                        if (!is_ptr(member) || child_by_class(member, "Humanoid", o) == 0)
                            continue;
                        float p[3]{};
                        if (!instance_position(member, o, p))
                            continue;
                        const float d = distance3(p, local_pos);
                        if (d <= 0.5f)
                            continue;
                        if (d < 200.f)
                            ++nearby;
                        if (d < nearest)
                        {
                            nearest = d;
                            nearest_name = instance_name(member, o);
                            const std::uint64_t h = child_by_class(member, "Humanoid", o);
                            nearest_hp = rdv<float>(h + o.hum_health);
                            nearest_max_hp = rdv<float>(h + o.hum_max_health);
                        }
                    }
                }

                std::printf("[%5ds] status hp %.0f/%.0f live %zu nearby<200m %d",
                    elapsed, hp, max_hp, members.size(), nearby);
                if (!nearest_name.empty())
                    std::printf(" nearest '%s' %.1fm %.0f/%.0f",
                        nearest_name.c_str(), nearest, nearest_hp, nearest_max_hp);
                if (local_ok)
                    print_position(" pos ", local_pos);
                std::printf("\n");
                std::fflush(stdout);
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }

        std::printf("[watch] done\n");
    }

    std::string read_animation_ids(uint64_t character, const offsets_t& o)
    {
        const uint64_t humanoid = character ? child_by_class(character, "Humanoid", o) : 0;
        const uint64_t animator = humanoid ? child_by_class(humanoid, "Animator", o) : 0;
        const uint64_t holder = animator ? rdv<uint64_t>(animator + o.anim_active) : 0;
        if (!is_ptr(holder))
            return {};

        std::vector<unsigned char> buffer(0x500, 0);
        SIZE_T got = 0;
        if (!ReadProcessMemory(g_proc, reinterpret_cast<LPCVOID>(holder),
                               buffer.data(), buffer.size(), &got) || got == 0)
            return {};

        std::string out;
        std::string run;
        for (std::size_t i = 0; i <= got; ++i)
        {
            const unsigned char c = i < got ? buffer[i] : 0;
            if (c >= 0x20 && c <= 0x7e)
            {
                run.push_back(static_cast<char>(c));
            }
            else
            {
                if (run.size() >= 6)
                {
                    out += run;
                    out += '|';
                }
                run.clear();
            }
        }
        return out;
    }

    void anim_watch(uint64_t ws, uint64_t players, uint64_t local_player,
                    const offsets_t& o, int seconds)
    {
        std::unordered_map<std::uint64_t, std::string> previous;
        const auto started = std::chrono::steady_clock::now();
        int last_status = -1;

        while (true)
        {
            const int elapsed = static_cast<int>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - started).count());
            if (elapsed >= seconds)
                break;

            const std::uint64_t live = child_by_name(ws, "Live", o);
            const std::vector<std::uint64_t> members = live ? children(live, o) : std::vector<std::uint64_t>{};
            const std::uint64_t model = local_player ? rdv<std::uint64_t>(local_player + o.player_model) : 0;

            float local_pos[3]{};
            const bool local_ok = is_ptr(model) && instance_position(model, o, local_pos);

            struct watched_t
            {
                std::uint64_t address;
                std::string name;
                float distance;
                float hp;
                float max_hp;
            };
            std::vector<watched_t> watched;
            if (is_ptr(model))
                watched.push_back({ model, instance_name(model, o), 0.f, 0.f, 0.f });

            if (local_ok)
            {
                for (std::uint64_t member : members)
                {
                    if (!is_ptr(member) || member == model || child_by_class(member, "Humanoid", o) == 0)
                        continue;
                    float p[3]{};
                    if (!instance_position(member, o, p))
                        continue;
                    const float d = distance3(p, local_pos);
                    if (d <= 0.5f || d > 45.f)
                        continue;
                    const std::uint64_t h = child_by_class(member, "Humanoid", o);
                    watched.push_back({ member, instance_name(member, o), d,
                        rdv<float>(h + o.hum_health), rdv<float>(h + o.hum_max_health) });
                }
            }
            if (watched.size() > 8)
                watched.resize(8);

            for (const watched_t& w : watched)
            {
                const std::string ids = read_animation_ids(w.address, o);
                if (ids.empty())
                    continue;
                auto it = previous.find(w.address);
                if (it != previous.end() && it->second == ids)
                    continue;
                previous[w.address] = ids;
                std::printf("[%4ds] ANIM %-22s %6.1fm", elapsed, w.name.c_str(), w.distance);
                if (w.max_hp > 0.f)
                    std::printf(" hp %.0f/%.0f", w.hp, w.max_hp);
                std::printf(" : %s\n", ids.c_str());
                std::fflush(stdout);
            }

            if (elapsed != last_status && (elapsed % 2) == 0)
            {
                last_status = elapsed;
                std::printf("[%4ds] animwatch %zu watched\n", elapsed, watched.size());
                std::fflush(stdout);
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(120));
        }

        std::printf("[animwatch] done\n");
    }

    struct track_info_t
    {
        std::uint64_t track = 0;
        std::string id;
        std::string name;
        float time = 0.f;
        float speed = 1.f;
    };

    // Collect distinct AnimationTrack instances reachable inside a memory block.
    void scan_block_for_tracks(uint64_t base, uint64_t size, uint64_t track_desc,
                               const offsets_t& o, std::vector<std::uint64_t>& out)
    {
        if (!is_ptr(base) || !is_ptr(track_desc))
            return;
        std::vector<unsigned char> buffer;
        if (!read_block(base, size, buffer))
            return;
        std::unordered_map<std::uint64_t, char> seen;
        for (std::size_t i = 0; i + 8 <= buffer.size(); i += 8)
        {
            std::uint64_t candidate = 0;
            std::memcpy(&candidate, buffer.data() + i, 8);
            if (!is_ptr(candidate) || in_module(candidate))
                continue;
            if (seen.find(candidate) != seen.end())
                continue;
            if (rdv<std::uint64_t>(candidate + o.class_desc) != track_desc)
                continue;
            seen.emplace(candidate, 1);
            out.push_back(candidate);
        }
    }

    // Locate the Animator member that points at the active-animation container.
    //
    // This build does not expose a stable vector slot: `Animator` inherits the
    // Instance layout, and `Instance::This` (0x8) is an engine handle rather
    // than the track array. The previous "first field whose target block holds
    // a track" heuristic therefore returned 0x8, which is the self handle.
    // Instead we evaluate every pointer field, count the tracks it reaches and
    // accept only a real heap block that is neither the Animator itself nor an
    // Instance. All candidates are logged so the daemon records them.
    uint64_t discover_container_offset(uint64_t animator, uint64_t track_desc, const offsets_t& o)
    {
        static uint64_t cached = 0;
        if (cached)
            return cached;

        auto acceptable = [&](uint64_t holder) -> bool
        {
            return is_ptr(holder) && !in_module(holder)
                && holder != animator && class_name(holder, o).empty();
        };

        // Fast path: the persisted slot is still an independent, track-bearing
        // block. (Skipped when it points at the Animator or another Instance.)
        if (o.anim_active && o.anim_active != o.instance_this)
        {
            const uint64_t holder = rdv<uint64_t>(animator + o.anim_active);
            if (acceptable(holder))
            {
                std::vector<std::uint64_t> tracks;
                scan_block_for_tracks(holder, 0x2000, track_desc, o, tracks);
                if (!tracks.empty())
                {
                    cached = o.anim_active;
                    std::printf("[anim] using persisted ActiveAnimations at animator+0x%llx (%zu tracks)\n",
                        static_cast<unsigned long long>(cached), tracks.size());
                    return cached;
                }
            }
        }

        struct candidate_t
        {
            uint64_t off = 0;
            uint64_t holder = 0;
            std::size_t tracks = 0;
            bool self = false;
            bool instance = false;
        };
        std::vector<candidate_t> candidates;

        for (uint64_t off = 0; off < 0x1400; off += 8)
        {
            const uint64_t holder = rdv<uint64_t>(animator + off);
            if (!is_ptr(holder) || in_module(holder))
                continue;
            std::vector<std::uint64_t> tracks;
            scan_block_for_tracks(holder, 0x2000, track_desc, o, tracks);
            if (tracks.empty())
                continue;

            candidate_t c;
            c.off = off;
            c.holder = holder;
            c.tracks = tracks.size();
            c.self = (holder == animator);
            c.instance = !class_name(holder, o).empty();
            candidates.push_back(c);
        }

        std::vector<std::uint64_t> direct;
        scan_block_for_tracks(animator, 0x2000, track_desc, o, direct);

        for (const candidate_t& c : candidates)
            std::printf("[animdiag] field +0x%llx holder 0x%llx self=%d instance=%d tracks=%zu\n",
                static_cast<unsigned long long>(c.off),
                static_cast<unsigned long long>(c.holder),
                c.self ? 1 : 0, c.instance ? 1 : 0, c.tracks);
        if (!direct.empty())
            std::printf("[animdiag] animator inline tracks=%zu (no single container)\n",
                direct.size());

        const candidate_t* best = nullptr;
        for (const candidate_t& c : candidates)
        {
            if (c.self || c.instance)
                continue;
            if (!best || c.tracks > best->tracks
                || (c.tracks == best->tracks && c.off < best->off))
                best = &c;
        }

        if (best)
        {
            cached = best->off;
            std::printf("[anim] discovered ActiveAnimations at animator+0x%llx (%zu tracks)\n",
                static_cast<unsigned long long>(cached), best->tracks);
            return cached;
        }

        return 0;
    }

    std::vector<track_info_t> read_active_tracks(uint64_t character, const offsets_t& o,
                                                 uint64_t track_desc)
    {
        std::vector<track_info_t> out;
        const uint64_t humanoid = character ? child_by_class(character, "Humanoid", o) : 0;
        const uint64_t animator = humanoid ? child_by_class(humanoid, "Animator", o) : 0;
        if (!is_ptr(animator) || !is_ptr(track_desc))
            return out;

        const uint64_t container_off = discover_container_offset(animator, track_desc, o);
        if (!container_off)
            return out;

        std::vector<std::uint64_t> tracks;
        const uint64_t holder = rdv<uint64_t>(animator + container_off);
        scan_block_for_tracks(holder, 0x2000, track_desc, o, tracks);

        for (std::uint64_t track : tracks)
        {
            std::vector<unsigned char> track_data;
            if (!read_block(track, 0x300, track_data))
                continue;

            track_info_t info;
            info.track = track;
            if (o.anim_time + 4 <= track_data.size())
                std::memcpy(&info.time, track_data.data() + o.anim_time, 4);
            if (o.anim_speed + 4 <= track_data.size())
                std::memcpy(&info.speed, track_data.data() + o.anim_speed, 4);

            std::uint64_t animation = 0;
            if (o.anim_track_anim + 8 <= track_data.size())
                std::memcpy(&animation, track_data.data() + o.anim_track_anim, 8);
            info.id = animation_asset_id(animation, o);
            info.name = instance_name(animation, o);
            out.push_back(std::move(info));
        }
        return out;
    }

    void anim_track_watch(uint64_t ws, uint64_t players, uint64_t local_player,
                          const offsets_t& o, int seconds)
    {
        // Resolve the class descriptors lazily: any spawned Humanoid works, so
        // we can wait for one when the local character is not loaded yet.
        std::uint64_t track_desc = 0;
        auto ensure_track_desc = [&]() -> std::uint64_t
        {
            const std::uint64_t model = local_player ? rdv<std::uint64_t>(local_player + o.player_model) : 0;
            std::uint64_t probe_humanoid = model ? child_by_class(model, "Humanoid", o) : 0;
            if (!is_ptr(probe_humanoid))
            {
                const std::uint64_t live0 = child_by_name(ws, "Live", o);
                for (std::uint64_t member : (live0 ? children(live0, o) : std::vector<std::uint64_t>{}))
                {
                    const std::uint64_t h = member ? child_by_class(member, "Humanoid", o) : 0;
                    if (is_ptr(h)) { probe_humanoid = h; break; }
                }
            }
            const std::uint64_t humanoid_desc = probe_humanoid ? rdv<std::uint64_t>(probe_humanoid + o.class_desc) : 0;
            const anim_descriptors_t& descs = anim_descriptors(humanoid_desc);
            return descs.track;
        };

        std::unordered_map<std::uint64_t, std::string> previous;
        const auto started = std::chrono::steady_clock::now();
        int last_status = -1;

        while (true)
        {
            const int elapsed = static_cast<int>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - started).count());
            if (elapsed >= seconds)
                break;

            if (!is_ptr(track_desc))
                track_desc = ensure_track_desc();

            const std::uint64_t live = child_by_name(ws, "Live", o);
            const std::vector<std::uint64_t> members = live ? children(live, o) : std::vector<std::uint64_t>{};
            const std::uint64_t current_model = local_player ? rdv<std::uint64_t>(local_player + o.player_model) : 0;

            float local_pos[3]{};
            const bool local_ok = is_ptr(current_model) && instance_position(current_model, o, local_pos);

            struct watched_t
            {
                std::uint64_t address;
                std::string name;
                float distance;
                float hp;
                float max_hp;
            };
            std::vector<watched_t> watched;
            if (is_ptr(current_model))
                watched.push_back({ current_model, instance_name(current_model, o), 0.f, 0.f, 0.f });

            for (std::uint64_t member : members)
            {
                if (!is_ptr(member) || member == current_model)
                    continue;
                const std::uint64_t h = child_by_class(member, "Humanoid", o);
                if (!is_ptr(h))
                    continue;

                float d = 0.f;
                if (local_ok)
                {
                    float p[3]{};
                    if (!instance_position(member, o, p))
                        continue;
                    d = distance3(p, local_pos);
                    if (d <= 0.5f || d > 45.f)
                        continue;
                }
                else if (watched.size() >= 8)
                {
                    continue;
                }

                watched.push_back({ member, instance_name(member, o), d,
                    rdv<float>(h + o.hum_health), rdv<float>(h + o.hum_max_health) });
                if (!local_ok && watched.size() >= 8)
                    break;
            }
            if (watched.size() > 8)
                watched.resize(8);

            for (const watched_t& w : watched)
            {
                const std::vector<track_info_t> tracks = read_active_tracks(w.address, o, track_desc);

                std::string signature;
                for (const track_info_t& t : tracks)
                {
                    signature += t.id.empty() ? "?" : t.id;
                    signature += ';';
                }

                auto it = previous.find(w.address);
                if (it != previous.end() && it->second == signature)
                    continue;
                previous[w.address] = signature;

                std::printf("[%4ds] TRACK %-22s %6.1fm", elapsed, w.name.c_str(), w.distance);
                if (w.max_hp > 0.f)
                    std::printf(" hp %.0f/%.0f", w.hp, w.max_hp);
                std::printf(" n=%zu\n", tracks.size());
                for (const track_info_t& t : tracks)
                {
                    std::printf("         t=%.2f speed=%.2f %s name='%s'\n", t.time, t.speed,
                        t.id.empty() ? "(no id)" : t.id.c_str(), t.name.c_str());
                }
                std::fflush(stdout);
            }

            if (elapsed != last_status && (elapsed % 2) == 0)
            {
                last_status = elapsed;
                std::printf("[%4ds] animtrack %zu watched\n", elapsed, watched.size());
                std::fflush(stdout);
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(120));
        }

        std::printf("[animtrack] done\n");
    }

    struct ad_track_t
    {
        uint64_t track = 0;
        float time = 0.f;
        float speed = 1.f;
        unsigned char playing = 0;
        std::string id;
    };

    bool ad_is_track(uint64_t p, uint64_t desc, const offsets_t& o)
    {
        return is_ptr(p) && !in_module(p) && rdv<uint64_t>(p + o.class_desc) == desc;
    }

    void ad_print_tracks(const char* label, uint64_t field_off, const char* kind,
                         uint64_t inner_off, uint64_t container, const offsets_t& o,
                         const std::vector<ad_track_t>& tracks)
    {
        std::printf("[deep] %s field+0x%llx %s+0x%llx container=0x%llx n=%zu\n",
            label,
            static_cast<unsigned long long>(field_off), kind,
            static_cast<unsigned long long>(inner_off),
            static_cast<unsigned long long>(container), tracks.size());
        for (const ad_track_t& t : tracks)
        {
            std::printf("[deep]     track=0x%llx t=%.3f speed=%.2f playing=%u id='%s'\n",
                static_cast<unsigned long long>(t.track), t.time, t.speed,
                static_cast<unsigned>(t.playing), t.id.c_str());
        }
    }

    // Scans one block for (a) direct AnimationTrack pointers and (b) embedded
    // {start, stop, end} vectors whose elements are AnimationTrack pointers.
    void ad_scan_block(const char* label, uint64_t field_off, const char* kind,
                       uint64_t inner_off, uint64_t block, std::size_t bytes,
                       uint64_t track_desc, const offsets_t& o,
                       std::unordered_map<uint64_t, char>& seen,
                       int& printed)
    {
        std::vector<unsigned char> buf;
        if (!read_block(block, bytes, buf))
            return;

        std::vector<ad_track_t> direct;
        for (std::size_t i = 0; i + 8 <= buf.size(); i += 8)
        {
            uint64_t c = 0;
            std::memcpy(&c, buf.data() + i, 8);
            if (!ad_is_track(c, track_desc, o) || seen.find(c) != seen.end())
                continue;
            seen.emplace(c, 1);
            ad_track_t t;
            t.track = c;
            t.time = rdv<float>(c + o.anim_time);
            t.speed = rdv<float>(c + o.anim_speed);
            t.playing = rdv<unsigned char>(c + o.anim_playing);
            const uint64_t anim = rdv<uint64_t>(c + o.anim_track_anim);
            t.id = animation_asset_id(anim, o);
            direct.push_back(std::move(t));
        }
        if (!direct.empty())
        {
            ad_print_tracks(label, field_off, kind, inner_off, block, o, direct);
            printed += static_cast<int>(direct.size());
        }

        for (std::size_t i = 0; i + 24 <= buf.size() && printed < 64; i += 8)
        {
            uint64_t start = 0, stop = 0, end = 0;
            std::memcpy(&start, buf.data() + i, 8);
            std::memcpy(&stop, buf.data() + i + 8, 8);
            std::memcpy(&end, buf.data() + i + 16, 8);
            if (!is_ptr(start) || !is_ptr(stop) || !is_ptr(end)
                || stop <= start || end < stop || end - start > 0x10000)
                continue;
            const uint64_t vbytes = stop - start;
            if (vbytes == 0 || (vbytes % 8) != 0 || vbytes > 0x4000)
                continue;
            const uint64_t first = rdv<uint64_t>(start);
            if (!ad_is_track(first, track_desc, o))
                continue;

            std::vector<uint64_t> elems;
            std::vector<unsigned char> arr;
            if (!read_block(start, static_cast<std::size_t>(vbytes), arr))
                continue;
            std::vector<ad_track_t> tracks;
            for (std::size_t j = 0; j + 8 <= arr.size(); j += 8)
            {
                uint64_t c = 0;
                std::memcpy(&c, arr.data() + j, 8);
                if (!ad_is_track(c, track_desc, o) || seen.find(c) != seen.end())
                    continue;
                seen.emplace(c, 1);
                ad_track_t t;
                t.track = c;
                t.time = rdv<float>(c + o.anim_time);
                t.speed = rdv<float>(c + o.anim_speed);
                t.playing = rdv<unsigned char>(c + o.anim_playing);
                const uint64_t anim = rdv<uint64_t>(c + o.anim_track_anim);
                t.id = animation_asset_id(anim, o);
                tracks.push_back(std::move(t));
            }
            if (!tracks.empty())
            {
                std::printf("[deep] %s field+0x%llx VECTOR@+0x%llx start=0x%llx stop=0x%llx end=0x%llx\n",
                    label, static_cast<unsigned long long>(field_off),
                    static_cast<unsigned long long>(inner_off + i),
                    static_cast<unsigned long long>(start),
                    static_cast<unsigned long long>(stop),
                    static_cast<unsigned long long>(end));
                ad_print_tracks(label, field_off, kind, inner_off + i, start, o, tracks);
                printed += static_cast<int>(tracks.size());
            }
        }
    }

    void anim_deep_watch(uint64_t ws, uint64_t players, uint64_t local_player,
                         const offsets_t& o, int seconds)
    {
        (void)players;
        const uint64_t model = local_player ? rdv<uint64_t>(local_player + o.player_model) : 0;
        const uint64_t humanoid = model ? child_by_class(model, "Humanoid", o) : 0;
        const uint64_t hdesc = humanoid ? rdv<uint64_t>(humanoid + o.class_desc) : 0;
        const uint64_t track_desc = is_ptr(hdesc) ? anim_descriptors(hdesc).track : 0;
        std::printf("[deep] track_desc=0x%llx seconds=%d\n",
            static_cast<unsigned long long>(track_desc), seconds);
        if (!is_ptr(track_desc))
            return;

        struct target_t { uint64_t model; std::string name; float dist; };
        std::vector<target_t> targets;
        float local_pos[3]{};
        const bool local_ok = is_ptr(model) && instance_position(model, o, local_pos);
        if (is_ptr(model))
            targets.push_back({ model, "local", 0.f });

        const uint64_t live = child_by_name(ws, "Live", o);
        for (uint64_t member : (live ? children(live, o) : std::vector<uint64_t>{}))
        {
            if (!is_ptr(member) || member == model)
                continue;
            if (!child_by_class(member, "Humanoid", o))
                continue;
            float d = 0.f;
            if (local_ok)
            {
                float p[3]{};
                if (!instance_position(member, o, p))
                    continue;
                d = distance3(p, local_pos);
                if (d > 90.f)
                    continue;
            }
            targets.push_back({ member, instance_name(member, o), d });
        }
        std::sort(targets.begin(), targets.end(), [](const target_t& a, const target_t& b) {
            return a.dist < b.dist;
        });
        if (targets.size() > 8)
            targets.resize(8);

        const auto started = std::chrono::steady_clock::now();
        while (true)
        {
            const int elapsed = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - started).count());
            if (elapsed >= seconds)
                break;

            const uint64_t cur_model = local_player ? rdv<uint64_t>(local_player + o.player_model) : 0;
            float cur_pos[3]{};
            const bool cur_ok = is_ptr(cur_model) && instance_position(cur_model, o, cur_pos);
            (void)cur_ok;

            std::printf("[deep] ==== t=%ds targets=%zu ====\n", elapsed, targets.size());
            for (const target_t& tg : targets)
            {
                const uint64_t h = child_by_class(tg.model, "Humanoid", o);
                const uint64_t animator = h ? child_by_class(h, "Animator", o) : 0;
                if (!is_ptr(animator))
                    continue;
                std::printf("[deep] target '%s' model=0x%llx animator=0x%llx\n",
                    tg.name.c_str(), static_cast<unsigned long long>(tg.model),
                    static_cast<unsigned long long>(animator));
                std::unordered_map<uint64_t, char> seen;
                int printed = 0;

                for (uint64_t off = 0; off < 0x1400 && printed < 64; off += 8)
                {
                    if (off == o.instance_this)
                        continue;
                    const uint64_t holder = rdv<uint64_t>(animator + off);
                    if (is_ptr(holder) && !in_module(holder) && holder != animator)
                    {
                        ad_scan_block(tg.name.c_str(), off, "holder", 0, holder,
                            0x2000, track_desc, o, seen, printed);
                    }
                    // Inline vector header at animator+off.
                    const uint64_t start = rdv<uint64_t>(animator + off);
                    const uint64_t stop = rdv<uint64_t>(animator + off + 8);
                    const uint64_t end = rdv<uint64_t>(animator + off + 16);
                    if (is_ptr(start) && is_ptr(stop) && is_ptr(end)
                        && stop > start && stop - start <= 0x4000
                        && ((stop - start) % 8) == 0)
                    {
                        if (ad_is_track(rdv<uint64_t>(start), track_desc, o))
                        {
                            std::printf("[deep] %s field+0x%llx INLINE-VECTOR start=0x%llx stop=0x%llx end=0x%llx\n",
                                tg.name.c_str(), static_cast<unsigned long long>(off),
                                static_cast<unsigned long long>(start),
                                static_cast<unsigned long long>(stop),
                                static_cast<unsigned long long>(end));
                            std::vector<unsigned char> arr;
                            if (read_block(start, static_cast<std::size_t>(stop - start), arr))
                            {
                                std::vector<ad_track_t> tracks;
                                for (std::size_t j = 0; j + 8 <= arr.size(); j += 8)
                                {
                                    uint64_t c = 0;
                                    std::memcpy(&c, arr.data() + j, 8);
                                    if (!ad_is_track(c, track_desc, o) || seen.find(c) != seen.end())
                                        continue;
                                    seen.emplace(c, 1);
                                    ad_track_t t;
                                    t.track = c;
                                    t.time = rdv<float>(c + o.anim_time);
                                    t.speed = rdv<float>(c + o.anim_speed);
                                    t.playing = rdv<unsigned char>(c + o.anim_playing);
                                    const uint64_t anim = rdv<uint64_t>(c + o.anim_track_anim);
                                    t.id = animation_asset_id(anim, o);
                                    tracks.push_back(std::move(t));
                                }
                                ad_print_tracks(tg.name.c_str(), off, "inline-vector", 0, start, o, tracks);
                                printed += static_cast<int>(tracks.size());
                            }
                        }
                    }
                }
                std::printf("[deep] target '%s' printed_tracks=%d\n", tg.name.c_str(), printed);
            }
            std::fflush(stdout);
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }
    }


    struct found_anchor
    {
        bool ok = false;
        uint64_t rva = 0;
        uint64_t object = 0;
        int score = 0;
    };

    found_anchor find_fake_datamodel(const std::vector<qword_ref>& pointers, const offsets_t& o,
                                     uint64_t& real_datamodel)
    {
        found_anchor best;
        real_datamodel = 0;

        for (const qword_ref& q : pointers)
        {
            uint64_t real = rdv<uint64_t>(q.value + o.fake_real);
            if (!is_ptr(real))
                continue;

            if (class_name(real, o) != "DataModel")
                continue;

            int score = 1;
            uint64_t game = rdv<uint64_t>(real + o.dm_game);
            uint64_t place = rdv<uint64_t>(real + o.dm_place);
            if (game != 0 && place != 0)
                score += 8;

            uint64_t ws = child_by_class(real, "Workspace", o);
            uint64_t pl = child_by_class(real, "Players", o);
            if (ws) score += 2;
            if (pl) score += 2;

            if (ws && pl)
            {
                // Require the Workspace back-reference. Several module slots
                // can point at the same FakeDataModel/DataModel pair and tie
                // at the maximum score; without this gate the dumper may
                // publish a secondary slot (e.g. 0x92aee80) that stops
                // resolving after the client restarts.
                uint64_t field = rdv<uint64_t>(real + o.dm_workspace);
                if (field != ws)
                    continue;
                score += 2;
            }
            else
            {
                continue;
            }

            if (g_verbose)
            {
                std::printf("    datamodel candidate rva 0x%llx obj 0x%llx name '%s' game %llu place %llu score %d\n",
                    static_cast<unsigned long long>(q.rva),
                    static_cast<unsigned long long>(q.value),
                    instance_name(real, o).c_str(),
                    static_cast<unsigned long long>(game),
                    static_cast<unsigned long long>(place),
                    score);
            }

            if (score > best.score)
            {
                best.ok = true;
                best.rva = q.rva;
                best.object = q.value;
                best.score = score;
                real_datamodel = real;
            }
        }

        return best;
    }

    bool matrix3_orthonormal(const float* m, float tolerance)
    {
        const float* r0 = m;
        const float* r1 = m + 3;
        const float* r2 = m + 6;

        auto dot = [](const float* a, const float* b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };

        const float len0 = dot(r0, r0);
        const float len1 = dot(r1, r1);
        const float len2 = dot(r2, r2);
        if (std::fabs(len0 - 1.f) > tolerance
            || std::fabs(len1 - 1.f) > tolerance
            || std::fabs(len2 - 1.f) > tolerance)
            return false;

        return std::fabs(dot(r0, r1)) < tolerance
            && std::fabs(dot(r0, r2)) < tolerance
            && std::fabs(dot(r1, r2)) < tolerance;
    }

    // VisualEngine::ViewMatrix is a combined view-projection matrix, not just
    // the view part. Its layout is:
    //   row 0/1 : the view axes scaled by the projection x/y factors
    //   row 2   : (0, 0, 0, near)
    //   row 3   : the camera look axis, with the usual translation in .w
    bool view_projection_ok(const float* m)
    {
        for (int i = 0; i < 16; ++i)
            if (!std::isfinite(m[i]))
                return false;

        if (std::fabs(m[8]) > 0.05f || std::fabs(m[9]) > 0.05f || std::fabs(m[10]) > 0.05f)
            return false;
        if (std::fabs(m[11]) < 1.0e-4f || std::fabs(m[11]) > 10.f)
            return false;

        const float len0 = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        const float len1 = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]);
        const float len3 = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
        if (len0 < 1.0e-4f || len1 < 1.0e-4f || std::fabs(len3 - 1.f) > 0.05f)
            return false;

        const float r0[3] = { m[0] / len0, m[1] / len0, m[2] / len0 };
        const float r1[3] = { m[4] / len1, m[5] / len1, m[6] / len1 };
        const float r3[3] = { m[12], m[13], m[14] };
        auto dot = [](const float* a, const float* b) {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        return std::fabs(dot(r0, r1)) < 0.10f
            && std::fabs(dot(r0, r3)) < 0.10f
            && std::fabs(dot(r1, r3)) < 0.10f;
    }

    struct window_size_t
    {
        int width = 0;
        int height = 0;
        HWND hwnd = nullptr;
    };

    window_size_t find_client_window(DWORD pid)
    {
        struct search_t
        {
            DWORD pid = 0;
            HWND best = nullptr;
            long area = 0;
        } search{ pid, nullptr, 0 };

        EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
            auto* state = reinterpret_cast<search_t*>(param);
            DWORD window_pid = 0;
            GetWindowThreadProcessId(hwnd, &window_pid);
            if (window_pid != state->pid || !IsWindowVisible(hwnd))
                return TRUE;

            RECT rect{};
            if (!GetClientRect(hwnd, &rect))
                return TRUE;

            const long area = (rect.right - rect.left) * (rect.bottom - rect.top);
            if (area > state->area)
            {
                state->area = area;
                state->best = hwnd;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));

        window_size_t out;
        out.hwnd = search.best;
        if (search.best)
        {
            RECT rect{};
            if (GetClientRect(search.best, &rect))
            {
                out.width = static_cast<int>(rect.right - rect.left);
                out.height = static_cast<int>(rect.bottom - rect.top);
            }
        }
        return out;
    }

    found_anchor find_visual_engine(const std::vector<qword_ref>& pointers, const offsets_t& o,
                                    uint64_t fake_datamodel, const int window_size[2])
    {
        found_anchor best;
        int considered = 0;

        for (const qword_ref& q : pointers)
        {
            float dims[2]{};
            if (!rd(q.value + o.ve_dimensions, dims))
                continue;
            if (!std::isfinite(dims[0]) || !std::isfinite(dims[1]))
                continue;
            if (dims[0] < 64.f || dims[1] < 64.f || dims[0] > 20000.f || dims[1] > 20000.f)
                continue;

            float view[16]{};
            if (!rd(q.value + o.ve_view, view))
                continue;
            bool view_ok = true;
            for (int i = 0; i < 16; ++i)
            {
                if (!std::isfinite(view[i]))
                {
                    view_ok = false;
                    break;
                }
            }
            if (!view_ok)
                continue;

            ++considered;

            int score = 1;
            if (view_projection_ok(view))
                score += 2;

            uint64_t render_view = rdv<uint64_t>(q.value + o.ve_render_view);
            if (is_ptr(render_view))
                score += 1;

            uint64_t linked = rdv<uint64_t>(q.value + o.ve_fake_dm);
            if (fake_datamodel && linked == fake_datamodel)
                score += 4;

            if (window_size[0] > 0 && window_size[1] > 0)
            {
                const float dx = std::fabs(dims[0] - static_cast<float>(window_size[0]));
                const float dy = std::fabs(dims[1] - static_cast<float>(window_size[1]));
                if (dx <= 8.f && dy <= 8.f)
                    score += 4;
            }

            if (g_verbose && score >= 2)
            {
                std::printf("    candidate rva 0x%llx dims %.0fx%.0f score %d\n",
                    static_cast<unsigned long long>(q.rva), dims[0], dims[1], score);
            }

            if (score > best.score)
            {
                best.ok = true;
                best.rva = q.rva;
                best.object = q.value;
                best.score = score;
            }
        }

        if (g_verbose)
            std::printf("    %d visual engine candidates considered\n", considered);

        return best;
    }
}

int main(int argc, char** argv)
{
    SetConsoleOutputCP(CP_UTF8);

    std::string offsets_path = "offsets.json";
    std::string write_path;
    bool force = false;
    bool allow_menu = false;
    bool probe = false;
    int watch_seconds = 0;
    int animwatch_seconds = 0;
    int animtrack_seconds = 0;
    int animdeep_seconds = 0;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--offsets" && i + 1 < argc) { offsets_path = argv[++i]; }
        else if (arg == "--write" && i + 1 < argc) { write_path = argv[++i]; }
        else if (arg == "--force") { force = true; }
        else if (arg == "--allow-menu") { allow_menu = true; }
        else if (arg == "--probe") { probe = true; }
        else if (arg == "--watch" && i + 1 < argc) { watch_seconds = std::atoi(argv[++i]); }
        else if (arg == "--animwatch" && i + 1 < argc) { animwatch_seconds = std::atoi(argv[++i]); }
        else if (arg == "--animtrack" && i + 1 < argc) { animtrack_seconds = std::atoi(argv[++i]); }
        else if (arg == "--animdeep" && i + 1 < argc) { animdeep_seconds = std::atoi(argv[++i]); }
        else if (arg == "--verbose") { g_verbose = true; }
        else if (arg == "--help" || arg == "-h")
        {
            std::printf(
                "nf-offsetdumper --offsets <file> [--write <file>] [--force] [--allow-menu] [--probe] [--watch <sec>] [--verbose]\n"
                "  Attaches to a running Roblox client, locates the FakeDataModel and\n"
                "  VisualEngine module pointers by validation scan, validates the core\n"
                "  offset set against live objects (other fields are carried over from\n"
                "  the template dump unverified), and can emit a rebased dump for the\n"
                "  running client version.\n"
                "  --probe prints the local character, players, Workspace children and\n"
                "  nearby Live/Thrown/Destructibles entries (read-only).\n"
                "  --watch <sec> polls the Live folder and reports new cue objects and\n"
                "  local HP for the given number of seconds (read-only).\n"
                "  Without --allow-menu the tool refuses to run outside a game.\n");
            return 0;
        }
    }

    const DWORD pid = find_pid();
    if (!pid)
    {
        std::printf("[!] RobloxPlayerBeta.exe is not running.\n");
        return 1;
    }

    g_proc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!g_proc)
    {
        std::printf("[!] OpenProcess failed (%lu).\n", GetLastError());
        return 1;
    }

    if (!find_module(pid))
    {
        std::printf("[!] Could not locate the Roblox module.\n");
        return 1;
    }

    const std::string image = process_image(pid);
    const std::string version = client_version_from_path(image);
    const window_size_t window = find_client_window(pid);
    const int window_size[2] = { window.width, window.height };

    std::printf("[i] pid %lu\n", static_cast<unsigned long>(pid));
    std::printf("[i] module base 0x%llx size 0x%llx\n",
        static_cast<unsigned long long>(g_base),
        static_cast<unsigned long long>(g_size));
    std::printf("[i] client %s\n", version.empty() ? "unknown" : version.c_str());
    std::printf("[i] client window %dx%d\n", window.width, window.height);
    std::printf("[i] image %s\n", image.empty() ? "unknown" : image.c_str());

    json root;
    try
    {
        std::ifstream file(offsets_path);
        if (!file.is_open())
        {
            std::printf("[!] cannot open %s\n", offsets_path.c_str());
            return 1;
        }
        file >> root;
    }
    catch (const std::exception& e)
    {
        std::printf("[!] bad offsets file: %s\n", e.what());
        return 1;
    }

    offsets_t o = load_offsets(root);
    const std::string stored_version = root.value("Roblox Version", std::string{});

    std::printf("[i] offsets file says %s\n", stored_version.empty() ? "?" : stored_version.c_str());
    std::printf("[*] collecting module pointers...\n");
    const auto pointers = collect_module_pointers();
    std::printf("[i] %zu heap pointers found in module data\n", pointers.size());

    uint64_t real_datamodel = 0;
    const found_anchor fake = find_fake_datamodel(pointers, o, real_datamodel);
    if (!fake.ok)
    {
        std::printf("[!] FakeDataModel pointer not found with the stored layout.\n");
        return 2;
    }

    std::printf("[+] FakeDataModel::Pointer rva 0x%llx (file has 0x%llx) score %d\n",
        static_cast<unsigned long long>(fake.rva),
        static_cast<unsigned long long>(off_ns(root, "FakeDataModel", "Pointer", 0)),
        fake.score);
    std::printf("[+] fake object 0x%llx -> real DataModel 0x%llx\n",
        static_cast<unsigned long long>(fake.object),
        static_cast<unsigned long long>(real_datamodel));

    const uint64_t live_game = rdv<uint64_t>(real_datamodel + o.dm_game);
    const uint64_t live_place = rdv<uint64_t>(real_datamodel + o.dm_place);
    if (live_game == 0 && live_place == 0 && !allow_menu)
    {
        std::printf("[!] client is not in a game (GameId/PlaceId are 0).\n"
                    "    Join a server first; use --allow-menu to probe the app UI.\n");
        return 6;
    }

    // GameId/PlaceId are nonzero even on the experience's main menu, so the only
    // reliable "in the world" signal is a local character: LocalPlayer -> Model
    // with a Humanoid and a HumanoidRootPart.
    // Animation watchers only need any spawned humanoid, so they may run without
    // a local character (e.g. while the user is at character select).
    const bool needs_local_character = animwatch_seconds <= 0 && animtrack_seconds <= 0;
    if (!allow_menu && needs_local_character)
    {
        const uint64_t players_pre = child_by_class(real_datamodel, "Players", o);
        const uint64_t local_pre = players_pre ? rdv<uint64_t>(players_pre + o.player_local) : 0;
        uint64_t model_pre = local_pre ? rdv<uint64_t>(local_pre + o.player_model) : 0;
        bool model_ok_pre = model_pre && class_name(model_pre, o) == "Model";
        if (!model_ok_pre && local_pre)
        {
            const uint64_t ws_pre = child_by_class(real_datamodel, "Workspace", o);
            model_pre = heal_player_model(local_pre, ws_pre, o, model_ok_pre);
        }
        const uint64_t humanoid_pre = model_pre ? child_by_class(model_pre, "Humanoid", o) : 0;
        const uint64_t root_pre = model_pre ? child_by_name(model_pre, "HumanoidRootPart", o) : 0;
        if (!(model_ok_pre && humanoid_pre && root_pre))
        {
            std::printf("[!] no character is loaded yet (Player.LocalPlayer has no ModelInstance).\n"
                        "    Enter a world with a character; use --allow-menu to probe without one.\n");
            return 7;
        }
    }

    const found_anchor visual = find_visual_engine(pointers, o, fake.object, window_size);
    if (!visual.ok)
    {
        std::printf("[!] VisualEngine pointer not found.\n");
        return 3;
    }

    std::printf("[+] VisualEngine::Pointer rva 0x%llx (file has 0x%llx) score %d\n",
        static_cast<unsigned long long>(visual.rva),
        static_cast<unsigned long long>(off_ns(root, "VisualEngine", "Pointer", 0)),
        visual.score);

    if (g_verbose)
    {
        float debug_view[16]{};
        rd(visual.object + o.ve_view, debug_view);
        std::printf("    view-projection check: %s\n",
            view_projection_ok(debug_view) ? "PASS" : "FAIL");
    }

    // ------------------------------------------------------------ validate
    std::printf("\n[*] validating stored property offsets against the live client\n\n");

    int pass = 0, fail = 0;
    auto check = [&](const char* what, bool ok, const char* detail) {
        std::printf("  %-46s %s %s\n", what, ok ? "PASS" : "FAIL", detail ? detail : "");
        ok ? ++pass : ++fail;
    };

    const std::string dm_class = class_name(real_datamodel, o);
    check("Instance.ClassDescriptor/ClassName", dm_class == "DataModel", dm_class.c_str());

    const std::string dm_name = instance_name(real_datamodel, o);
    check("Instance.NameContainer/Name", !dm_name.empty(), dm_name.c_str());

    const uint64_t ws = child_by_class(real_datamodel, "Workspace", o);
    check("Instance.ChildrenStart/ChildrenEnd (Workspace)", ws != 0, "");

    const uint64_t players = child_by_class(real_datamodel, "Players", o);
    check("Instance.Children walk (Players)", players != 0, "");

    const uint64_t lighting = child_by_class(real_datamodel, "Lighting", o);
    check("Instance.Children walk (Lighting)", lighting != 0, "");

    bool dm_workspace_ok = ws && rdv<uint64_t>(real_datamodel + o.dm_workspace) == ws;
    if (!dm_workspace_ok && ws)
    {
        // Same structural heal as Workspace.CurrentCamera below: the target
        // (the Workspace instance found by the class walk) is known, so adopt
        // the slot near the stored offset that actually points at it.
        const uintptr_t lo = o.dm_workspace > 0x100 ? o.dm_workspace - 0x100 : 0;
        const uintptr_t hi = o.dm_workspace + 0x100;
        uintptr_t found = 0;
        for (uintptr_t off = lo; off <= hi; off += 8)
        {
            if (rdv<uint64_t>(real_datamodel + off) == ws)
            {
                found = off;
                break;
            }
        }
        if (found)
        {
            std::printf("[+] auto-rebased DataModel.Workspace 0x%llx -> 0x%llx\n",
                static_cast<unsigned long long>(o.dm_workspace),
                static_cast<unsigned long long>(found));
            o.dm_workspace = found;
            dm_workspace_ok = true;
        }
    }
    check("DataModel.Workspace field", dm_workspace_ok, "");

    const uint64_t game_id = rdv<uint64_t>(real_datamodel + o.dm_game);
    const uint64_t place_id = rdv<uint64_t>(real_datamodel + o.dm_place);
    check("DataModel.GameId/PlaceId", true, (std::to_string(game_id) + "/" + std::to_string(place_id)).c_str());

    uint64_t camera_field = ws ? rdv<uint64_t>(ws + o.ws_camera) : 0;
    bool camera_field_ok = camera_field && class_name(camera_field, o) == "Camera";
    uint64_t camera = camera_field_ok
        ? camera_field
        : (ws ? child_by_class(ws, "Camera", o) : 0);

    // Workspace's own fields can shift between client versions while inherited
    // Instance fields stay put. If the stored CurrentCamera slot no longer
    // points at the Camera child, look for that pointer near the stored slot
    // and adopt the new offset.
    if (!camera_field_ok && ws && camera)
    {
        const uintptr_t lo = o.ws_camera > 0x100 ? o.ws_camera - 0x100 : 0;
        const uintptr_t hi = o.ws_camera + 0x100;
        uintptr_t found = 0;
        for (uintptr_t off = lo; off <= hi; off += 8)
        {
            if (rdv<uint64_t>(ws + off) == camera)
            {
                found = off;
                break;
            }
        }

        if (found)
        {
            std::printf("[+] auto-rebased Workspace.CurrentCamera 0x%llx -> 0x%llx\n",
                static_cast<unsigned long long>(o.ws_camera),
                static_cast<unsigned long long>(found));
            o.ws_camera = found;
            camera_field = camera;
            camera_field_ok = true;
        }
    }

    if (g_verbose && ws)
    {
        std::printf("    ws.CurrentCamera field 0x%llx class '%s' resolved 0x%llx\n",
            static_cast<unsigned long long>(camera_field),
            camera_field ? class_name(camera_field, o).c_str() : "",
            static_cast<unsigned long long>(camera));
    }
    check("Workspace.CurrentCamera", camera_field_ok, "");

    const uint64_t local_player = players ? rdv<uint64_t>(players + o.player_local) : 0;
    check("Player.LocalPlayer", local_player && class_name(local_player, o) == "Player", "");

    uint64_t model = local_player ? rdv<uint64_t>(local_player + o.player_model) : 0;
    bool model_ok = model && class_name(model, o) == "Model";
    if (!model_ok && local_player)
        model = heal_player_model(local_player, ws, o, model_ok);

    check("Player.ModelInstance", model_ok, "");

    const uint64_t humanoid = model ? child_by_class(model, "Humanoid", o) : 0;
    float health = 0.f, max_health = 0.f;
    if (humanoid)
    {
        health = rdv<float>(humanoid + o.hum_health);
        max_health = rdv<float>(humanoid + o.hum_max_health);
    }
    const bool health_ok = humanoid && std::isfinite(health) && std::isfinite(max_health)
        && health > 0.f && max_health > 0.f && health <= max_health + 1.f && max_health < 1.0e6f;
    check("Humanoid.Health/MaxHealth", health_ok,
        (std::to_string(health) + "/" + std::to_string(max_health)).c_str());

    const uint64_t root_part = model ? child_by_name(model, "HumanoidRootPart", o) : 0;
    const uint64_t primitive = root_part ? rdv<uint64_t>(root_part + o.part_primitive) : 0;
    float part_pos[3]{}, part_size[3]{};
    if (primitive)
    {
        rd(primitive + o.prim_position, part_pos);
        rd(primitive + o.prim_size, part_size);
    }
    const bool part_ok = primitive
        && std::isfinite(part_pos[0]) && std::isfinite(part_size[0])
        && part_size[0] > 0.f && part_size[0] < 5000.f;
    check("BasePart.Primitive / Primitive.Position/Size", part_ok, "");

    float cam_pos[3]{}, cam_rot[9]{};
    float cam_fov = 0.f;
    if (camera)
    {
        rd(camera + o.cam_position, cam_pos);
        rd(camera + o.cam_rotation, cam_rot);
        cam_fov = rdv<float>(camera + o.cam_fov);
        if (g_verbose)
        {
            std::printf("    camera pos %.3f %.3f %.3f\n", cam_pos[0], cam_pos[1], cam_pos[2]);
            std::printf("    camera rot [%.3f %.3f %.3f] [%.3f %.3f %.3f] [%.3f %.3f %.3f]\n",
                cam_rot[0], cam_rot[1], cam_rot[2], cam_rot[3], cam_rot[4], cam_rot[5],
                cam_rot[6], cam_rot[7], cam_rot[8]);
        }
    }
    check("Camera.Position/Rotation", camera && std::isfinite(cam_pos[0]) && matrix3_orthonormal(cam_rot, 0.2f), "");
    const bool fov_ok = std::isfinite(cam_fov)
        && ((cam_fov > 0.2f && cam_fov < 3.2f) || (cam_fov > 10.f && cam_fov < 180.f));
    const float fov_degrees = cam_fov <= 3.2f ? cam_fov * 57.29578f : cam_fov;
    char fov_text[48]{};
    std::snprintf(fov_text, sizeof(fov_text), "%.1f deg", fov_degrees);
    check("Camera.FieldOfView", fov_ok, fov_text);

    if (camera && part_ok)
    {
        const float dx = cam_pos[0] - part_pos[0];
        const float dy = cam_pos[1] - part_pos[1];
        const float dz = cam_pos[2] - part_pos[2];
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        check("Camera distance to local character", dist < 100.f, std::to_string(dist).c_str());
    }

    float dims[2]{}, view[16]{};
    if (visual.object)
    {
        rd(visual.object + o.ve_dimensions, dims);
        rd(visual.object + o.ve_view, view);
    }
    const bool view_ok = visual.object && view_projection_ok(view);
    check("VisualEngine.Dimensions/ViewMatrix", view_ok,
        (std::to_string(static_cast<int>(dims[0])) + "x" + std::to_string(static_cast<int>(dims[1]))).c_str());

    std::printf("\n  %d passed, %d failed\n", pass, fail);

    if (probe)
    {
        probe_world(real_datamodel, ws, players, local_player, model, o);
        return fail == 0 ? 0 : 4;
    }

    if (watch_seconds > 0)
    {
        watch_world(real_datamodel, ws, players, local_player, o, watch_seconds);
        return fail == 0 ? 0 : 4;
    }

    if (animwatch_seconds > 0)
    {
        anim_watch(ws, players, local_player, o, animwatch_seconds);
        return fail == 0 ? 0 : 4;
    }

    if (animdeep_seconds > 0)
    {
        anim_deep_watch(ws, players, local_player, o, animdeep_seconds);
        return fail == 0 ? 0 : 4;
    }

    if (animtrack_seconds > 0)
    {
        anim_track_watch(ws, players, local_player, o, animtrack_seconds);
        return fail == 0 ? 0 : 4;
    }

    if (write_path.empty())
    {
        std::printf("\n[i] no --write given; nothing written.\n");
        return fail == 0 ? 0 : 4;
    }

    if (fail > 0 && !force)
    {
        std::printf("\n[!] refusing to write a dump with failed checks (use --force).\n");
        return 4;
    }

    root["Source"] = "NIGHTFALL rebase";
    root["Roblox Version"] = version;
    root["Dumped With"] = "nf-offsetdumper";
    root["Dumper Version"] = "1.0";
    {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char when[64]{};
        std::snprintf(when, sizeof(when), "%02d:%02d %02d/%02d/%04d",
            st.wHour, st.wMinute, st.wDay, st.wMonth, st.wYear);
        root["Dumped At"] = when;
    }
    root["Offsets"]["FakeDataModel"]["Pointer"] = fake.rva;
    root["Offsets"]["VisualEngine"]["Pointer"] = visual.rva;
    // Workspace fields can shift independently of Instance fields; keep the
    // resolved slot so the next client version starts from the right place.
    root["Offsets"]["Workspace"]["CurrentCamera"] = o.ws_camera;
    root["Offsets"]["Player"]["ModelInstance"] = o.player_model;
    root["Offsets"]["DataModel"]["Workspace"] = o.dm_workspace;

    // Never re-emit third-party provider metadata carried in from the
    // template dump, and keep the field count honest: only the values
    // rewritten above (plus the structural checks in the validation pass)
    // were verified against the live client. Everything else in the dump
    // is template carry-over - say so loudly instead of implying a fully
    // rediscovered dump.
    root.erase("Discord");
    root.erase("Source Code");
    {
        uint64_t total_fields = 0;
        if (root.contains("Offsets") && root["Offsets"].is_object())
        {
            for (auto& ns_item : root["Offsets"].items())
            {
                if (!ns_item.value().is_object()) continue;
                for (auto& field_item : ns_item.value().items())
                {
                    if (field_item.value().is_number()) ++total_fields;
                }
            }
        }
        root["Total Offsets"] = total_fields;
        std::printf("\n[!] %llu offset fields in this dump; only %d structural checks ran live - "
                    "fields not rewritten above are carried over from the template unverified.\n",
            static_cast<unsigned long long>(total_fields), pass);
    }

    // Structurally recover the Animator active-animation container slot and
    // persist it so the injector can read AnimationTrack instances without a
    // fixed (and easily stale) offset.
    if (is_ptr(model))
    {
        const uint64_t humanoid = child_by_class(model, "Humanoid", o);
        const uint64_t animator = humanoid ? child_by_class(humanoid, "Animator", o) : 0;
        const uint64_t humanoid_desc = humanoid ? rdv<uint64_t>(humanoid + o.class_desc) : 0;
        const anim_descriptors_t& descs = anim_descriptors(humanoid_desc);
        if (is_ptr(animator) && is_ptr(descs.track))
        {
            const uint64_t container_off = discover_container_offset(animator, descs.track, o);
            if (container_off)
            {
                root["Offsets"]["Animator"]["ActiveAnimations"] = container_off;
                root["Offsets"]["AnimationTrack"]["Animation"] = o.anim_track_anim;
                root["Offsets"]["AnimationTrack"]["TimePosition"] = o.anim_time;
                root["Offsets"]["AnimationTrack"]["Speed"] = o.anim_speed;
            }
        }
    }

    // GuiObject.Text + Player.DisplayName structural discovery.
    // Stage 1: leaderboard Player labels carry player display names as
    // std::string properties. The Text field offset is the one whose string
    // value differs on (almost) every label — voted by distinct values, so
    // constant strings (instance name, locale) cannot win spuriously.
    // Stage 2: with label texts known, scan Player instances for the same
    // strings to locate the true DisplayName field offset (the template's
    // Player.DisplayName slot actually holds the username on this client).
    {
        const uint64_t pgui = is_ptr(local_player) ? child_by_name(local_player, "PlayerGui", o) : 0;
        const uint64_t lb = pgui ? child_by_name(pgui, "LeaderboardGui", o) : 0;
        const uint64_t mf = lb ? child_by_name(lb, "MainFrame", o) : 0;
        const uint64_t scroll = mf ? child_by_name(mf, "ScrollingFrame", o) : 0;
        std::vector<uint64_t> labels;
        if (is_ptr(scroll))
        {
            for (uint64_t row : children(scroll, o))
            {
                if (instance_name(row, o) != "PlayerFrame")
                    continue;
                uint64_t inner = child_by_name(row, "PlayerFrame", o);
                if (!is_ptr(inner))
                    inner = row;
                const uint64_t label = child_by_name(inner, "Player", o);
                if (is_ptr(label))
                    labels.push_back(label);
            }
        }

        auto printable = [](const std::string& s) {
            if (s.size() < 3 || s.size() > 64)
                return false;
            for (unsigned char c : s)
                if (c < 32 || c > 126)
                    return false;
            return true;
        };

        uint64_t text_off = 0;
        if (!labels.empty())
        {
            struct vote_t { uint64_t off; int votes; std::vector<std::string> distinct; };
            std::vector<vote_t> votes;
            for (uint64_t label : labels)
            {
                const std::string own_name = instance_name(label, o);
                for (uint64_t off = 0; off < 0x1000; off += 8)
                {
                    const std::string s = read_std_string(label + off);
                    if (!printable(s) || s == own_name)
                        continue;
                    bool bumped = false;
                    for (auto& v : votes)
                    {
                        if (v.off != off)
                            continue;
                        ++v.votes;
                        bool seen = false;
                        for (const auto& d : v.distinct)
                            if (d == s) { seen = true; break; }
                        if (!seen)
                            v.distinct.push_back(s);
                        bumped = true;
                        break;
                    }
                    if (!bumped)
                        votes.push_back({ off, 1, { s } });
                }
            }
            int best_score = -1;
            for (const auto& v : votes)
            {
                const int distinct = static_cast<int>(v.distinct.size());
                const int need = static_cast<int>((labels.size() * 3) / 5);
                if (v.votes >= need && distinct >= 3 && distinct > best_score)
                {
                    best_score = distinct;
                    text_off = v.off;
                }
            }
        }

        if (text_off != 0)
        {
            root["Offsets"]["GuiObject"]["Text"] = text_off;
            std::printf("[+] GuiObject::Text discovered at 0x%llx (%zu labels)\n",
                static_cast<unsigned long long>(text_off), labels.size());

            // Stage 2: true DisplayName offset inside Player instances.
            std::vector<std::string> label_texts;
            for (uint64_t label : labels)
            {
                std::string s = read_std_string(label + text_off);
                if (!s.empty())
                    label_texts.push_back(s);
            }
            std::vector<std::pair<uint64_t, int>> dvotes;
            if (is_ptr(players) && !label_texts.empty())
            {
                for (uint64_t pl : children(players, o))
                {
                    if (class_name(pl, o) != "Player")
                        continue;
                    for (uint64_t off = 0; off < 0x8000; off += 8)
                    {
                        const std::string s = read_std_string(pl + off);
                        if (s.empty())
                            continue;
                        bool known = false;
                        for (const auto& lt : label_texts)
                            if (s == lt) { known = true; break; }
                        if (!known)
                            continue;
                        bool bumped = false;
                        for (auto& v : dvotes)
                            if (v.first == off) { ++v.second; bumped = true; break; }
                        if (!bumped)
                            dvotes.emplace_back(off, 1);
                        break; // one matching string per player is enough
                    }
                }
            }
            uint64_t best_disp = 0;
            int best_dvotes = 0;
            for (const auto& v : dvotes)
                if (v.second > best_dvotes) { best_dvotes = v.second; best_disp = v.first; }
            if (best_disp != 0 && best_dvotes >= 2)
            {
                root["Offsets"]["Player"]["DisplayName"] = best_disp;
                std::printf("[+] Player::DisplayName discovered at 0x%llx (%d player votes)\n",
                    static_cast<unsigned long long>(best_disp), best_dvotes);
            }
            else
            {
                std::printf("[!] Player::DisplayName discovery inconclusive (votes=%d)\n", best_dvotes);
            }
        }
        else
        {
            std::printf("[!] GuiObject::Text discovery inconclusive (%zu labels) - template value kept\n", labels.size());
        }
    }

    std::ofstream out(write_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        std::printf("[!] cannot write %s\n", write_path.c_str());
        return 5;
    }
    out << root.dump(2);
    std::printf("\n[+] wrote %s for %s (FakeDataModel 0x%llx, VisualEngine 0x%llx)\n",
        write_path.c_str(), version.c_str(),
        static_cast<unsigned long long>(fake.rva),
        static_cast<unsigned long long>(visual.rva));
    return 0;
}
