#define NOMINMAX

#include <windows.h>
#include <TlHelp32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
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
        // BasePart / Primitive
        uint64_t part_primitive = 0, prim_position = 0, prim_size = 0, prim_owner = 0;
        // VisualEngine
        uint64_t ve_dimensions = 0xB10, ve_view = 0x1B0, ve_render_view = 0xC50, ve_fake_dm = 0xAF0;
        // Camera
        uint64_t cam_position = 0xE4, cam_rotation = 0xC0, cam_fov = 0x128;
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

    // --------------------------------------------------------------- search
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
                // DataModel::Workspace must point back to the Workspace child.
                uint64_t field = rdv<uint64_t>(real + o.dm_workspace);
                if (field == ws) score += 2;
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

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--offsets" && i + 1 < argc) { offsets_path = argv[++i]; }
        else if (arg == "--write" && i + 1 < argc) { write_path = argv[++i]; }
        else if (arg == "--force") { force = true; }
        else if (arg == "--allow-menu") { allow_menu = true; }
        else if (arg == "--verbose") { g_verbose = true; }
        else if (arg == "--help" || arg == "-h")
        {
            std::printf(
                "nf-offsetdumper --offsets <file> [--write <file>] [--force] [--allow-menu] [--verbose]\n"
                "  Attaches to a running Roblox client, locates the FakeDataModel and\n"
                "  VisualEngine module pointers by validation scan, checks every offset\n"
                "  against live objects, and can emit a rebased dump for the running\n"
                "  client version.\n"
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
    if (!allow_menu)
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

    check("DataModel.Workspace field", ws && rdv<uint64_t>(real_datamodel + o.dm_workspace) == ws, "");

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
