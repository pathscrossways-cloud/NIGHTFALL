#include "include.hxx"
#include <Offsets/OffsetLoader.hpp>
#include <Offsets/OffsetUpdater.hpp>
#include <Offsets/SelfUpdate.hpp>
#include <features/config/config.h>
#include <features/modnotifier/modnotifier.h>
#include <cstring>
#include <exception>
#include <filesystem>
#include <vector>

#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

// ---------------------------------------------------------------------------
// Crash diagnostics: write a minidump next to the exe on any unhandled
// exception / terminate / abort (e.g. nightfall-crash-20261212-115407.dmp).
// Installed as the very first thing in main(), before any worker thread is
// spawned. Best-effort only: if dump creation fails for any reason the
// process still terminates through the normal path (WER), nothing changes.
//
// COVERAGE LIMIT (verified 2026-12-12, heap hunt): this handler CANNOT
// capture fail-fast terminations. STATUS_HEAP_CORRUPTION (0xc0000374)
// detected inside ntdll and __fastfail/CRT-abort paths (0xc0000409) kill
// the process via int 0x29 without dispatching to SEH unhandled-exception
// filters or std::terminate - hence recurring 0xc0000374 crashes produced
// no .dmp, while ordinary unhandled SEH and escaping C++ exceptions do.
// There is no reliable public callback for fastfail; heap-corruption
// stacks must be obtained from a diagnostic build (ASan / PageHeap),
// not from this handler. It remains for the classes it can reach.
// ---------------------------------------------------------------------------
namespace
{
    volatile LONG g_dump_written = 0;

    // No C++ objects with destructors in this function: it uses __try/__except.
    void write_minidump_impl(EXCEPTION_POINTERS* info)
    {
        if (InterlockedExchange(&g_dump_written, 1) != 0)
            return;

        __try
        {
            char path[1024]{};
            DWORD len = GetModuleFileNameA(nullptr, path, static_cast<DWORD>(sizeof(path)));
            DWORD pos = 0;
            if (len > 0 && len < sizeof(path))
            {
                pos = len;
                while (pos > 0 && path[pos - 1] != '\\' && path[pos - 1] != '/')
                    --pos;
            }
            if (pos > sizeof(path) - 48)
                return;

            SYSTEMTIME st{};
            GetLocalTime(&st);
            const int written = wsprintfA(path + pos,
                "nightfall-crash-%04u%02u%02u-%02u%02u%02u.dmp",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            if (written <= 0)
                return;

            HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return;

            MINIDUMP_EXCEPTION_INFORMATION mei{};
            mei.ThreadId = GetCurrentThreadId();
            mei.ClientPointers = FALSE;
            mei.ExceptionPointers = info;

            MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithHandleData),
                info ? &mei : nullptr, nullptr, nullptr);
            CloseHandle(file);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    LONG WINAPI crash_filter(EXCEPTION_POINTERS* info)
    {
        write_minidump_impl(info);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void crash_terminate_handler()
    {
        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        EXCEPTION_RECORD rec{};
        rec.ExceptionCode = 0xE0000001; // marker: std::terminate path
        EXCEPTION_POINTERS ep{};
        ep.ExceptionRecord = &rec;
        ep.ContextRecord = &ctx;
        write_minidump_impl(&ep);
        // Returning lets std::terminate proceed to abort(), which raises the
        // fast-fail; the once-guard above keeps that from dumping twice.
    }

    void install_crash_handler()
    {
        SetUnhandledExceptionFilter(crash_filter);
        std::set_terminate(crash_terminate_handler);
    }
}

int main(int argc, char** argv)
{
    install_crash_handler();

    // Match the display's real pixel grid so the overlay lines up with the
    // Roblox window on scaled (125%/150%/...) monitors instead of being
    // bitmap-stretched and blurry.
    if (HMODULE user32 = GetModuleHandleA("user32.dll"))
    {
        using set_dpi_context_fn = BOOL(WINAPI*)(HANDLE);
        auto set_dpi_context = reinterpret_cast<set_dpi_context_fn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (set_dpi_context)
            set_dpi_context(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))); // PER_MONITOR_AWARE_V2
    }

    // Resolve offsets relative to the exe, not the launch directory.
    // (Configs use absolute shared paths via config::base_dir(); see config.cpp.)
    {
        char exe_path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
        if (length > 0 && length < MAX_PATH)
        {
            std::error_code ec;
            std::filesystem::current_path(std::filesystem::path(exe_path).parent_path(), ec);
        }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Self-update: pull a newer build from the repository if one exists and
    // relaunch into it. Skipped with --no-update / --skip-update.
    {
        bool skip_update = false, check_only = false;
        for (int i = 1; i < argc; ++i)
        {
            if (!std::strcmp(argv[i], "--no-update") || !std::strcmp(argv[i], "--skip-update"))
                skip_update = true;
            if (!std::strcmp(argv[i], "--check-update"))
                check_only = true;
        }

        if (self_update::Run(skip_update, check_only))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            return 0;
        }
        if (check_only)
            return 0;
    }

    // Load external config (rebranding) first
    external_config::load();

    printf("=== %s ===\n\n", external_config::cheat_name.c_str());

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "--help" || arg == "-h") {
            printf("Usage: %s [--update-offsets [version]]\n", argv[0]);
            printf("  --update-offsets        Fetch the latest offsets.json and exit\n");
            printf("  --update-offsets <ver>  Fetch offsets for a specific Roblox version\n");
            return 0;
        }

        if (arg == "--update-offsets") {
            std::string expected = (i + 1 < argc) ? argv[i + 1] : "";
            OffsetUpdater::Result result = OffsetUpdater::UpdateLatest(expected);

            if (!result.ok) {
                printf("[offsets] update failed: %s\n", result.message.c_str());
                return 1;
            }

            printf("[offsets] %s\n", result.message.c_str());
            int loaded = OffsetLoader::LoadOffsets();
            printf("[offsets] load result: %d\n", loaded);
            return (loaded == 1) ? 0 : 1;
        }
    }

    static const char* BINARY_NAME = ("RobloxPlayerBeta.exe");

    printf("Waiting for Roblox...\n");
    while (!memory->find_process_id(BINARY_NAME))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    printf("Roblox found!\n");

    while (!memory->attach_to_process(BINARY_NAME))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    printf("Attached to Roblox!\n");

    while (!memory->find_module_address(BINARY_NAME))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    printf("Module found!\n");

    // Determine the running Roblox version before touching offsets.
    std::string robloxVersion = OffsetLoader::GetRobloxVersionFromProcess(memory->get_process_handle(), memory->get_process_id());

    if (external_config::offsets_auto_update) {
        OffsetUpdater::Result update = OffsetUpdater::EnsureOffsets(robloxVersion);
        if (!update.message.empty())
            printf("[offsets] %s\n", update.message.c_str());
    }

    // Load offsets from JSON (creates offsets.json if missing)
    int offsetResult = OffsetLoader::LoadOffsets();
    if (offsetResult == -1) {
        printf("WARNING: offsets.json has errors, using built-in defaults\n");
    }

    bool version_mismatch = false;

    if (OffsetLoader::WasLoadedFromJson()) {
        std::string expectedVersion = OffsetLoader::GetExpectedVersion();
        if (!robloxVersion.empty() && !expectedVersion.empty() && robloxVersion != expectedVersion) {
            version_mismatch = true;
            printf("\n");
            printf("========================================\n");
            printf("  WARNING: Roblox version mismatch!\n");
            printf("========================================\n");
            printf("  Offsets version: %s\n", expectedVersion.c_str());
            printf("  Roblox version:  %s\n", robloxVersion.c_str());
            printf("\n");
            printf("  Your offsets are OUTDATED.\n");
            printf("\n");
            printf("  AUTOMATIC UPDATE FAILED.\n");
            printf("  The cheat could not download matching offsets\n");
            printf("  from the configured provider.\n");
            printf("\n");
            printf("  HOW TO UPDATE MANUALLY:\n");
            printf("  1. Run: NIGHTFALL.exe --update-offsets\n");
            printf("  2. Or download offsets.json from\n");
            printf("     %s\n", update_config::OffsetsLatestUrl().c_str());
            printf("  3. Save it next to NIGHTFALL.exe and restart\n");
            printf("========================================\n");
            printf("\n");
            printf("Press ENTER to continue with outdated offsets (may crash)...\n");
            std::cin.get();
        }
    } else {
        if (!robloxVersion.empty() && robloxVersion != Offsets::ClientVersion) {
            version_mismatch = true;
            printf("\n");
            printf("========================================\n");
            printf("  WARNING: Built-in offsets are outdated!\n");
            printf("========================================\n");
            printf("  Built-in version: %s\n", Offsets::ClientVersion.c_str());
            printf("  Roblox version:   %s\n", robloxVersion.c_str());
            printf("\n");
            printf("  HOW TO FIX:\n");
            printf("  1. Run: NIGHTFALL.exe --update-offsets\n");
            printf("  2. Or download offsets.json from\n");
            printf("     %s\n", update_config::OffsetsLatestUrl().c_str());
            printf("  3. Save it next to NIGHTFALL.exe and restart\n");
            printf("========================================\n");
            printf("\n");
            printf("Press ENTER to continue with outdated offsets (may crash)...\n");
            std::cin.get();
        }
    }

    // Wait for game to fully load (DataModel + Players must be valid).
    // The configured RVA is tried first. For the c1f9 client lineage, several
    // module slots can point at the same FakeDataModel; one automatic dump
    // selected a slot that later stopped resolving. Validate each candidate
    // end-to-end (real DataModel class + Players child) instead of trusting
    // a nonzero pointer, and fail with diagnostics instead of waiting forever.
    printf("Waiting for game to load...\n");
    std::vector<std::uintptr_t> fake_candidates;
    fake_candidates.push_back(static_cast<std::uintptr_t>(Offsets::FakeDataModel::Pointer));
    if (robloxVersion == "version-c1f9d027352b4852")
    {
        fake_candidates.push_back(0x940d350);
        fake_candidates.push_back(0x940d558);
        fake_candidates.push_back(0x940d570);
        fake_candidates.push_back(0x940edf8);
    }

    auto player_list_is_valid = [](const rbx::instance_t& instance) {
        return instance.address != 0 && instance.get_class_name() == "Players";
    };

    std::uint64_t fake_datamodel = 0;
    std::uintptr_t used_fake_rva = Offsets::FakeDataModel::Pointer;
    bool resolved = false;
    bool refreshed_offsets = false;
    const auto load_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    auto refresh_deadline = load_deadline + std::chrono::seconds(30);

    while (true)
    {
        const std::uint64_t module_base = memory->get_module_address();
        std::string last_chain;

        for (std::uintptr_t rva : fake_candidates)
        {
            const std::uint64_t candidate_fake = module_base
                ? memory->read<std::uint64_t>(module_base + rva) : 0;
            if (candidate_fake == 0)
            {
                last_chain = "RVA 0x" + std::to_string(rva) + " -> fake=0";
                continue;
            }

            const std::uint64_t candidate_real = memory->read<std::uint64_t>(
                candidate_fake + Offsets::FakeDataModel::RealDataModel);
            if (candidate_real == 0)
            {
                last_chain = "RVA 0x" + std::to_string(rva) + " -> fake nonzero, real=0";
                continue;
            }

            rbx::instance_t candidate_datamodel(candidate_real);
            const std::string dm_class = candidate_datamodel.get_class_name();
            if (dm_class != "DataModel")
            {
                last_chain = "RVA 0x" + std::to_string(rva) + " -> real class '" + dm_class + "'";
                continue;
            }

            rbx::instance_t candidate_players = candidate_datamodel.find_first_child_by_class("Players");
            if (!player_list_is_valid(candidate_players))
            {
                last_chain = "RVA 0x" + std::to_string(rva) + " -> DataModel without valid Players";
                continue;
            }

            fake_datamodel = candidate_fake;
            used_fake_rva = rva;
            game::datamodel = candidate_datamodel;
            game::players = candidate_players;
            resolved = true;
            break;
        }

        if (resolved)
            break;

        const auto now = std::chrono::steady_clock::now();
        if (!refreshed_offsets && now >= load_deadline)
        {
            printf("[load] FakeDataModel chain did not resolve within 30s (%s); refreshing offsets once...\n",
                   last_chain.c_str());
            if (external_config::offsets_auto_update)
            {
                OffsetUpdater::Result refresh = OffsetUpdater::EnsureOffsets(robloxVersion);
                if (!refresh.message.empty())
                    printf("[offsets] %s\n", refresh.message.c_str());
            }
            if (OffsetLoader::LoadOffsets() == 1)
            {
                fake_candidates.clear();
                fake_candidates.push_back(static_cast<std::uintptr_t>(Offsets::FakeDataModel::Pointer));
                if (robloxVersion == "version-c1f9d027352b4852")
                {
                    fake_candidates.push_back(0x940d350);
                    fake_candidates.push_back(0x940d558);
                    fake_candidates.push_back(0x940d570);
                    fake_candidates.push_back(0x940edf8);
                }
            }
            refreshed_offsets = true;
            refresh_deadline = now + std::chrono::seconds(30);
        }

        if (refreshed_offsets && now >= refresh_deadline)
        {
            printf("\n========================================\n");
            printf("  ERROR: Could not resolve DataModel/Players.\n");
            printf("  Client: %s\n", robloxVersion.c_str());
            printf("  Configured FakeDataModel RVA: 0x%llx\n",
                   static_cast<unsigned long long>(Offsets::FakeDataModel::Pointer));
            printf("  Last chain: %s\n", last_chain.c_str());
            printf("  The offsets file is stale or wrong for this client.\n");
            printf("  Delete offsets.json next to NIGHTFALL.exe, restart,\n");
            printf("  or run: NIGHTFALL.exe --update-offsets %s\n", robloxVersion.c_str());
            printf("========================================\n");
            return 1;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    if (used_fake_rva != Offsets::FakeDataModel::Pointer)
    {
        printf("[load] recovered with alternate FakeDataModel RVA 0x%llx (configured 0x%llx)\n",
               static_cast<unsigned long long>(used_fake_rva),
               static_cast<unsigned long long>(Offsets::FakeDataModel::Pointer));
        Offsets::FakeDataModel::Pointer = used_fake_rva;
    }
    game::visengine = {memory->read<std::uint64_t>(memory->get_module_address() + Offsets::VisualEngine::Pointer)};
    printf("Game loaded!\n");

    // Validate all offsets by reading through them
    {
        int total = 0, valid = 0;
        std::string fails;
        #define VFAIL(name) do { fails += "  [FAIL] " name "\n"; } while(0)
        #define VCHECK(name, val) do { total++; if ((val) != 0) valid++; else VFAIL(name); } while(0)
        #define VREAD(name, base, off) [&]() -> std::uint64_t { total++; if ((base) == 0) { VFAIL(name); return 0; } try { auto v = memory->read<std::uint64_t>((base) + (off)); if (v != 0) { valid++; return v; } } catch (...) {} VFAIL(name); return 0; }()
        #define VFLOAT(name, base, off, lo, hi) do { total++; try { float v = memory->read<float>((base) + (off)); if (v >= (lo) && v <= (hi)) valid++; else VFAIL(name); } catch (...) { VFAIL(name); } } while(0)

        // Core
        VCHECK("FakeDataModel::Pointer", fake_datamodel);
        VCHECK("DataModel", game::datamodel.address);
        VCHECK("VisualEngine::Pointer", game::visengine.address);
        VCHECK("Players", game::players.address);

        // Services
        std::uint64_t workspace = game::datamodel.address ? game::datamodel.find_first_child_by_class("Workspace").address : 0;
        VCHECK("Workspace", workspace);
        std::uint64_t lighting = game::datamodel.address ? game::datamodel.find_first_child_by_class("Lighting").address : 0;
        VCHECK("Lighting", lighting);
        VCHECK("TextChatService", game::datamodel.address ? game::datamodel.find_first_child_by_class("TextChatService").address : 0);
        VCHECK("RunService", game::datamodel.address ? game::datamodel.find_first_child_by_class("RunService").address : 0);
        VCHECK("UserInputService", game::datamodel.address ? game::datamodel.find_first_child_by_class("UserInputService").address : 0);
        VCHECK("CoreGui", game::datamodel.address ? game::datamodel.find_first_child_by_class("CoreGui").address : 0);

        // Workspace
        std::uint64_t camera = VREAD("Workspace::CurrentCamera", workspace, Offsets::Workspace::CurrentCamera);
        std::uint64_t world = VREAD("Workspace::World", workspace, Offsets::Workspace::World);

        // Camera
        if (camera) { VREAD("Camera::CameraSubject", camera, Offsets::Camera::CameraSubject); VFLOAT("Camera::FieldOfView", camera, Offsets::Camera::FieldOfView, 1.0f, 180.0f); }

        // Player
        std::uint64_t local_player = 0;
        if (game::players.address) { local_player = VREAD("Player::LocalPlayer", game::players.address, Offsets::Player::LocalPlayer); if (local_player) { VREAD("Player::ModelInstance", local_player, Offsets::Player::ModelInstance); } }

        // VisualEngine
        std::uint64_t render_view = VREAD("VisualEngine::RenderView", game::visengine.address, Offsets::VisualEngine::RenderView);
        if (render_view) { VREAD("RenderView::VisualEngine", render_view, Offsets::RenderView::VisualEngine); VREAD("RenderView::DeviceD3D11", render_view, Offsets::RenderView::DeviceD3D11); }

        // World
        if (world) { VFLOAT("World::Gravity", world, Offsets::World::Gravity, 0.1f, 10000.0f); VREAD("World::Primitives", world, Offsets::World::Primitives); }

        // Lighting
        if (lighting) { VFLOAT("Lighting::Brightness", lighting, Offsets::Lighting::Brightness, 0.0f, 100.0f); VFLOAT("Lighting::ClockTime", lighting, Offsets::Lighting::ClockTime, -1.0f, 48.0f); }

        // DataModel props
        if (game::datamodel.address) { VREAD("DataModel::GameId", game::datamodel.address, Offsets::DataModel::GameId); VREAD("DataModel::PlaceId", game::datamodel.address, Offsets::DataModel::PlaceId); VREAD("DataModel::ScriptContext", game::datamodel.address, Offsets::DataModel::ScriptContext); }

        // Instance structure
        if (game::players.address) {
            try { auto cs = memory->read<std::uint64_t>(game::players.address + Offsets::Instance::ChildrenStart); auto s = memory->read<std::uint64_t>(cs); auto e = memory->read<std::uint64_t>(cs + Offsets::Instance::ChildrenEnd); total++; if (s && e && e > s) valid++; else VFAIL("Instance::Children"); } catch (...) { total++; VFAIL("Instance::Children"); }
            try { auto np = memory->read<std::uint64_t>(game::players.address + Offsets::Instance::Name); auto n = memory->read_string(np); total++; if (n == "Players") valid++; else VFAIL("Instance::Name"); } catch (...) { total++; VFAIL("Instance::Name"); }
            try { auto cd = memory->read<std::uint64_t>(game::players.address + Offsets::Instance::ClassDescriptor); auto cn = memory->read<std::uint64_t>(cd + Offsets::Instance::ClassName); auto c = memory->read_string(cn); total++; if (c == "Players") valid++; else VFAIL("Instance::ClassName"); } catch (...) { total++; VFAIL("Instance::ClassName"); }
        }

        // Humanoid
        if (local_player) { try { auto m = rbx::player_t(local_player).get_model_instance(); if (m.address) { auto h = rbx::instance_t(m.address).find_first_child("Humanoid"); if (h.address) { VFLOAT("Humanoid::Health", h.address, Offsets::Humanoid::Health, 0.0f, 1000000.0f); VFLOAT("Humanoid::MaxHealth", h.address, Offsets::Humanoid::MaxHealth, 0.1f, 1000000.0f); VFLOAT("Humanoid::Walkspeed", h.address, Offsets::Humanoid::Walkspeed, 0.0f, 10000.0f); VFLOAT("Humanoid::JumpPower", h.address, Offsets::Humanoid::JumpPower, 0.0f, 10000.0f); } } } catch (...) {} }

        // TaskScheduler
        try { auto ts = memory->read<std::uint64_t>(memory->get_module_address() + Offsets::TaskScheduler::Pointer); total++; if (ts) valid++; else VFAIL("TaskScheduler::Pointer"); } catch (...) { total++; VFAIL("TaskScheduler::Pointer"); }

        #undef VFAIL
        #undef VCHECK
        #undef VREAD
        #undef VFLOAT

        char summary[64];
        snprintf(summary, sizeof(summary), "=== %d/%d offsets valid ===\n", valid, total);
        settings::globals::offset_validation_result = "\n=== Offset Validation ===\n" + fails + summary;
        printf("%s", settings::globals::offset_validation_result.c_str());
    }

    std::thread(cache::run).detach();
    std::thread(modnotifier::run).detach();
    std::this_thread::sleep_for(std::chrono::milliseconds(25));

    if (!InitializeStorage())
    {
        printf("failed to initialize storage\n");
        printf("\nPress ENTER to exit...\n");
        std::cin.get();
        return 1;
    }

    std::thread(AutoRescanHandler).detach();
    std::thread(movement::run).detach();
    std::thread(lighting::run).detach();
    std::thread(exploits::headless::run).detach();
    std::thread(exploits::korblox::run).detach();
    std::thread(deepwoken::run).detach();
    std::this_thread::sleep_for(std::chrono::milliseconds(25));

    // Autoload config if set
    if (!external_config::autoload_config.empty())
    {
        if (config::config_exists(external_config::autoload_config))
        {
            config::load_config(external_config::autoload_config);
            printf("Autoloaded config: %s\n", external_config::autoload_config.c_str());
        }
        else
        {
            printf("Autoload config '%s' not found, using defaults\n", external_config::autoload_config.c_str());
        }
    }

    if (!render->create_window())
    {
        printf("failed to create window\n");
        printf("\nPress ENTER to exit...\n");
        std::cin.get();
        return 1;
    }

    if (!render->create_device())
    {
        printf("failed to create device\n");
        printf("\nPress ENTER to exit...\n");
        std::cin.get();
        return 1;
    }

    if (!render->create_imgui())
    {
        printf("failed to create imgui\n");
        printf("\nPress ENTER to exit...\n");
        std::cin.get();
        return 1;
    }

    if (!Menu::Initialize(render->detail->window, render->detail->device, render->detail->device_context))
    {
        printf("failed to initialize menu\n");
        printf("\nPress ENTER to exit...\n");
        std::cin.get();
        return 1;
    }

    // Loading finished: hide the startup console (prints still go to it if the
    // window is reshown; loader log capture is unaffected after this point).
    if (HWND console_wnd = GetConsoleWindow())
        ShowWindow(console_wnd, SW_HIDE);


    static auto last_pid_check = std::chrono::steady_clock::now();

    while (true)
    {
        // Check if Roblox is still running
        if (std::chrono::steady_clock::now() - last_pid_check > std::chrono::milliseconds(500))
        {
            DWORD exit_code = 0;
            HANDLE proc = memory->get_process_handle();
            if (proc == nullptr || proc == INVALID_HANDLE_VALUE ||
                (GetExitCodeProcess(proc, &exit_code) && exit_code != STILL_ACTIVE) ||
                memory->find_process_id(BINARY_NAME) == 0)
            {
                Menu::Shutdown();
                render->running = false;
                std::exit(0);
            }
            last_pid_check = std::chrono::steady_clock::now();
        }

        render->start_render();

        if (settings::menu::shutdown_requested)
        {
            Menu::Shutdown();
            render->running = false;
            std::exit(0);
        }

        if (!should_render_ui())
        {
            render->end_render();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        render->render_visuals();

        if (render->running)
        {
            render->render_menu();
        }

        render->end_render();

    }

    return 0;
}
