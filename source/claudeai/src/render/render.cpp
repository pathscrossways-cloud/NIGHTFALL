#define IMGUI_DEFINE_MATH_OPERATORS
#include <render/render.h>

#include <dwmapi.h>
#include <cstdio>
#include <chrono>
#include <thread>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cfloat>
#include <random>
#include <filesystem>
#include <string>

#include <settings.h>
#include <features/esp/esp.h>
#include <cache/cache.h>
#include <features/esp/parser/meshparser.h>
#include <features/deepwoken/deepwoken.h>
#include <memory/memory.h>
#include <game/game.h>
#include <Offsets/Offsets.hpp>
#include <menu/keybind/keybind.h>
#include "../src/menu/menu.h"
#include <features/config/config.h>
#include <features/modnotifier/modnotifier.h>
#include <features/leaderboard/leaderboard.h>
#include <cstring>
#include <cstdlib>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

// Streamproof: exclude the overlay window from capture (Discord/Medal/OBS
// screen sharing). Falls back to WDA_MONITOR where EXCLUDEFROMCAPTURE is
// unavailable (older Windows builds).
static void apply_streamproof_affinity(HWND hwnd, bool enabled)
{
	if (!hwnd)
		return;
	if (enabled)
	{
		if (!SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE))
			SetWindowDisplayAffinity(hwnd, WDA_MONITOR);
	}
	else
	{
		SetWindowDisplayAffinity(hwnd, WDA_NONE);
	}
}

namespace helper
{
	void draw_text_outlined(ImDrawList* draw, ImFont* font, float font_size, ImVec2 pos, ImU32 col, const char* text_begin, const char* text_end = nullptr);
	void box(ImVec2& c1, ImVec2& c2, ImU32 color);
	void corner_box(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 col, float thickness = 1.f);
}
#include "../../ext/font/tahoma.h"
#include "../../ext/font/sp7.h"
#include "../../ext/font/arial.h"
#include "../../ext/font/config/font_config.h"
#include "../../ext/imgui/imgui.h"
#include "../../ext/imgui/imgui_internal.h"
#include "../../ext/imgui/misc/imgui_freetype.h"
#include "../../ext/imgui/addons/imgui_addons.h"
#include "textures/texture.h"
#include "3d/main_api.hpp"
#include "3d/parsers/obj_parser.hpp"
#include "3d/texture/texture_cache.hpp"
#include <features/avatarmanager/avatarmanager.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Defined further below (after create_device); declared here so the
// resize/device-recovery paths above it can query backend state.
extern bool imgui_initialized;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
	{
		return true;
	}

	switch (msg)
	{
	case WM_SYSCOMMAND:
		if ((wParam & 0xfff0) == SC_KEYMENU)
		{
			return 0;
		}
		break;

	case WM_SYSKEYDOWN:
		if (wParam == VK_F4) {
			// Let the render loop shut down cleanly instead of destroying the
			// window out from under the D3D swap chain.
			settings::menu::shutdown_requested = true;
			return 0;
		}
		break;

	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	case WM_CLOSE:
		return 0;
	}

	return DefWindowProcA(hwnd, msg, wParam, lParam);
}

render_t::render_t()
{
	detail = std::make_unique<detail_t>();
}

namespace
{
	std::string executable_directory()
	{
		char buffer[MAX_PATH]{};
		const DWORD length = GetModuleFileNameA(nullptr, buffer, static_cast<DWORD>(sizeof(buffer)));
		if (length == 0 || length >= sizeof(buffer))
			return ".";

		return std::filesystem::path(std::string(buffer, length)).parent_path().string();
	}

	std::string make_private_window_name()
	{
		return external_config::cheat_name.empty() ? "NIGHTFALL" : external_config::cheat_name;
	}


	HICON load_icon_file(const std::filesystem::path& path, int width, int height)
	{
		if (!std::filesystem::exists(path))
			return nullptr;

		return static_cast<HICON>(LoadImageA(
			nullptr,
			path.string().c_str(),
			IMAGE_ICON,
			width,
			height,
			LR_LOADFROMFILE));
	}

	HICON load_icon_resource(int resource_id, int width, int height)
	{
		return static_cast<HICON>(LoadImageA(
			GetModuleHandleA(nullptr),
			MAKEINTRESOURCEA(resource_id),
			IMAGE_ICON,
			width,
			height,
			0));
	}

	void load_window_icons(detail_t& detail)
	{
		const std::filesystem::path assets = std::filesystem::path(executable_directory()) / "assets";
		const std::filesystem::path icon_path = assets / "nightfall.ico";

		detail.icon_large = load_icon_file(icon_path, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
		detail.icon_small = load_icon_file(icon_path, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));

		if (!detail.icon_large)
			detail.icon_large = load_icon_resource(101, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
		if (!detail.icon_small)
			detail.icon_small = load_icon_resource(101, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
	}
}

render_t::~render_t()
{
	destroy_imgui();
	destroy_window();
	destroy_device();
}

bool render_t::create_window()
{
	load_window_icons(*detail);

	detail->window_class.cbSize = sizeof(detail->window_class);
	detail->window_class.style = CS_CLASSDC;
	detail->window_class_name = make_private_window_name();
	detail->window_title = detail->window_class_name;
	detail->window_class.lpszClassName = detail->window_class_name.c_str();
	detail->window_class.hInstance = GetModuleHandleA(0);
	detail->window_class.lpfnWndProc = wnd_proc;
	detail->window_class.hIcon = detail->icon_large ? detail->icon_large : LoadIconA(nullptr, IDI_APPLICATION);
	detail->window_class.hIconSm = detail->icon_small ? detail->icon_small : LoadIconA(nullptr, IDI_APPLICATION);

	RegisterClassExA(&detail->window_class);

	detail->window = CreateWindowExA(
		WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
		detail->window_class.lpszClassName,
		detail->window_title.c_str(),
		WS_POPUP,
		0,
		0,
		GetSystemMetrics(SM_CXSCREEN),
		GetSystemMetrics(SM_CYSCREEN),
		0,
		0,
		detail->window_class.hInstance,
		0
	);

	if (!detail->window)
	{
		return false;
	}

	if (detail->icon_large)
		SendMessageA(detail->window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(detail->icon_large));
	if (detail->icon_small)
		SendMessageA(detail->window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(detail->icon_small));

	SetLayeredWindowAttributes(detail->window, RGB(0, 0, 0), BYTE(255), LWA_ALPHA);

	RECT client_area{};
	RECT window_area{};

	GetClientRect(detail->window, &client_area);
	GetWindowRect(detail->window, &window_area);

	POINT diff{};
	ClientToScreen(detail->window, &diff);

	MARGINS margins
	{
		window_area.left + (diff.x - window_area.left),
		window_area.top + (diff.y - window_area.top),
		window_area.right,
		window_area.bottom,
	};

	DwmExtendFrameIntoClientArea(detail->window, &margins);

	ShowWindow(detail->window, SW_SHOWNOACTIVATE);
	UpdateWindow(detail->window);
	apply_streamproof_affinity(detail->window, settings::menu::streamproof);

	return true;
}

// Keeps the overlay glued to the Roblox client area so it never covers the
// rest of the desktop. Also resizes the swap chain so the image stays sharp
// instead of being stretched when the Roblox window changes size.
bool render_t::update_bounds()
{
	if (!detail->window)
		return false;

	HWND roblox = game::get_roblox_window();
	if (!roblox || !IsWindow(roblox) || !IsWindowVisible(roblox) || IsIconic(roblox))
	{
		if (IsWindowVisible(detail->window))
			ShowWindow(detail->window, SW_HIDE);
		detail->bounds_valid = false;
		return false;
	}

	RECT client{};
	if (!GetClientRect(roblox, &client))
		return false;

	POINT top_left{ client.left, client.top };
	if (!ClientToScreen(roblox, &top_left))
		return false;

	const int width = client.right - client.left;
	const int height = client.bottom - client.top;
	if (width < 64 || height < 64)
		return false;

	const bool moved = !detail->bounds_valid
		|| detail->bounds_x != top_left.x
		|| detail->bounds_y != top_left.y
		|| detail->bounds_w != width
		|| detail->bounds_h != height;

	if (moved)
	{
		bool resize_ok = true;
		if (detail->swap_chain && detail->device_context)
		{
			detail->device_context->OMSetRenderTargets(0, nullptr, nullptr);
			if (detail->render_target_view)
			{
				detail->render_target_view->Release();
				detail->render_target_view = nullptr;
			}

			// Standard DX11 resize pairing: invalidate the ImGui backend's
			// device objects before ResizeBuffers, recreate them after.
			if (imgui_initialized)
				ImGui_ImplDX11_InvalidateDeviceObjects();

			const HRESULT resized = detail->swap_chain->ResizeBuffers(0,
				static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
			resize_ok = SUCCEEDED(resized);
			if (!resize_ok)
			{
				std::printf("[overlay] ResizeBuffers failed (0x%08lx)\n", static_cast<unsigned long>(resized));
				if (resized == DXGI_ERROR_DEVICE_REMOVED || resized == DXGI_ERROR_DEVICE_RESET)
					detail->device_lost = true;
			}

			ID3D11Texture2D* back_buffer{ nullptr };
			if (SUCCEEDED(detail->swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) && back_buffer)
			{
				if (FAILED(detail->device->CreateRenderTargetView(back_buffer, nullptr, &detail->render_target_view)))
					resize_ok = false;
				back_buffer->Release();
			}
			else if (resize_ok)
			{
				// Resize claimed success but exposed no back buffer: do not
				// present into a target we do not have.
				resize_ok = false;
			}

			if (imgui_initialized && detail->device && detail->device_context)
				ImGui_ImplDX11_CreateDeviceObjects();
		}

		SetWindowPos(detail->window, HWND_TOPMOST, top_left.x, top_left.y, width, height,
			SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);

		detail->bounds_x = top_left.x;
		detail->bounds_y = top_left.y;
		detail->bounds_w = width;
		detail->bounds_h = height;
		// Only a successful resize leaves bounds valid. On failure this
		// stays false so the next frame retries (and end_render skips
		// Present instead of presenting a stale/zero-size target).
		detail->bounds_valid = resize_ok;
	}
	else if (!IsWindowVisible(detail->window))
	{
		ShowWindow(detail->window, SW_SHOWNOACTIVATE);
	}

	return true;
}

// The overlay must be click-through while hidden so the game keeps receiving
// mouse input, and must capture input while the menu is open. Previously the
// WS_EX_TRANSPARENT flag was never removed, which made the menu unusable.
//
// WS_EX_NOACTIVATE is present in ALL states (except the text-input
// exception): without it, clicking the overlay activated it, keyboard
// focus left Roblox, and WASD/game keys went to the overlay instead of
// the game. NOACTIVATE windows still receive mouse messages (wnd_proc
// forwards every message to ImGui_ImplWin32_WndProcHandler first), so
// sliders/buttons keep working while the game keeps keyboard focus.
// allow_activation=true (ImGuiIO WantTextInput only) lifts NOACTIVATE so
// typed text reaches ImGui; the caller then SetForegroundWindow()s us.
void render_t::apply_window_style(bool allow_activation)
{
	if (!detail->window)
		return;

	LONG_PTR ex_style = WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST;
	const bool click_through = !running;
	if (click_through)
		ex_style |= WS_EX_TRANSPARENT;
	if (!allow_activation)
		ex_style |= WS_EX_NOACTIVATE;

	detail->click_through = click_through;
	SetWindowLongPtrA(detail->window, GWL_EXSTYLE, ex_style);
	SetWindowPos(detail->window, HWND_TOPMOST, 0, 0, 0, 0,
		SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

bool render_t::create_device(bool show_error)
{
	DXGI_SWAP_CHAIN_DESC swap_chain_desc{};

	swap_chain_desc.BufferCount = 1;

	swap_chain_desc.BufferDesc.Width = 0;
	swap_chain_desc.BufferDesc.Height = 0;
	swap_chain_desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;

	swap_chain_desc.OutputWindow = detail->window;

	swap_chain_desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
	swap_chain_desc.Windowed = 1;

	swap_chain_desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;

	swap_chain_desc.SampleDesc.Count = 2;
	swap_chain_desc.SampleDesc.Quality = 0;

	swap_chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;

	D3D_FEATURE_LEVEL feature_level;
	D3D_FEATURE_LEVEL feature_level_list[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

	HRESULT result = D3D11CreateDeviceAndSwapChain(
		nullptr,
		D3D_DRIVER_TYPE_HARDWARE,
		nullptr,
		0,
		feature_level_list,
		2,
		D3D11_SDK_VERSION,
		&swap_chain_desc,
		&detail->swap_chain,
		&detail->device,
		&feature_level,
		&detail->device_context
	);

	if (result == DXGI_ERROR_UNSUPPORTED)
	{
		result = D3D11CreateDeviceAndSwapChain(
			nullptr,
			D3D_DRIVER_TYPE_WARP,
			nullptr,
			0,
			feature_level_list,
			2,
			D3D11_SDK_VERSION,
			&swap_chain_desc,
			&detail->swap_chain,
			&detail->device,
			&feature_level,
			&detail->device_context
		);
	}

	if (result != S_OK || !detail->swap_chain || !detail->device)
	{
		// The outputs may be null here; dereferencing swap_chain would crash.
		// show_error=false during throttled recovery retries (no modal spam).
		if (show_error)
			MessageBoxA(nullptr, "This software can not run on your computer.", "Critical Problem", MB_ICONERROR | MB_OK);
		return false;
	}

	ID3D11Texture2D* back_buffer{ nullptr };
	detail->swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer));

	if (back_buffer)
	{
		detail->device->CreateRenderTargetView(back_buffer, nullptr, &detail->render_target_view);
		back_buffer->Release();

		return true;
	}

	return false;
}

bool imgui_initialized = false;

bool render_t::create_imgui()
{
	using namespace ImGui;
	CreateContext();

	float main_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(::MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));

	ImGuiStyle& style = ImGui::GetStyle();
	ImGuiIO& io = ImGui::GetIO(); (void)io;
	io.IniFilename = nullptr;

	ImGui::StyleColorsDark();

	style.WindowRounding = 0;
	style.ChildRounding = 0;
	style.FrameRounding = 0;
	style.ScrollbarRounding = 0;
	style.GrabRounding = 0;
	style.PopupRounding = 0;
	style.TabRounding = 0;

	style.WindowBorderSize = 1;
	style.FrameBorderSize = 1;
	style.PopupBorderSize = 1;

	style.WindowPadding = ImVec2(8, 8);
	style.ChildPadding = ImVec2(6, 6);
	style.FramePadding = ImVec2(2, 2);
	style.ItemSpacing = ImVec2(8, 6);
	style.ItemInnerSpacing = ImVec2(3, 3);
	style.CellPadding = ImVec2(2, 1);

	style.WindowMinSize = ImVec2(0, 0);
	style.GrabMinSize = 10;
	style.ScrollbarSize = 1;

	style.Colors[ImGuiCol_WindowBg] = ImColor(16, 16, 16);
	style.Colors[ImGuiCol_ChildBg] = ImColor(17, 17, 17);
	style.Colors[ImGuiCol_PopupBg] = ImColor(16, 16, 16);
	style.Colors[ImGuiCol_MenuBarBg] = ImColor(20, 20, 20);

	style.Colors[ImGuiCol_SliderGrab] = ImColor(118, 125, 216);
	style.Colors[ImGuiCol_SliderGrabActive] = style.Colors[ImGuiCol_SliderGrab];
	style.Colors[ImGuiCol_SliderGrabActive].w = 0.5f;
	style.Colors[ImGuiCol_TextSelectedBg] = style.Colors[ImGuiCol_SliderGrabActive];

	style.Colors[ImGuiCol_ScrollbarBg] = ImVec4();
	style.Colors[ImGuiCol_ScrollbarGrab] = style.Colors[ImGuiCol_SliderGrabActive];
	style.Colors[ImGuiCol_ScrollbarGrabHovered] = style.Colors[ImGuiCol_ScrollbarGrab];
	style.Colors[ImGuiCol_ScrollbarGrabActive] = style.Colors[ImGuiCol_ScrollbarGrab];

	style.Colors[ImGuiCol_Border] = ImColor(82, 82, 82, 150);
	style.Colors[ImGuiCol_BorderShadow] = ImColor(0, 0, 0);
	style.Colors[ImGuiCol_Separator] = ImColor(58, 58, 58);

	style.Colors[ImGuiCol_Text] = ImColor(255, 255, 255);
	style.Colors[ImGuiCol_TextDisabled] = ImColor(146, 146, 146);

	style.Colors[ImGuiCol_FrameBg] = ImColor(13, 13, 13);
	style.Colors[ImGuiCol_FrameBgHovered] = ImColor(16, 16, 16);
	style.Colors[ImGuiCol_FrameBgActive] = ImColor(11, 11, 11);
	style.Colors[ImGuiCol_FrameBgShadow] = ImColor(0, 0, 0, 140);

	style.Colors[ImGuiCol_Button] = ImColor(23, 23, 23);
	style.Colors[ImGuiCol_ButtonHovered] = ImColor(27, 27, 27);
	style.Colors[ImGuiCol_ButtonActive] = ImColor(20, 20, 20);
	style.Colors[ImGuiCol_ButtonShadow] = ImColor(0, 0, 0, 20);

	style.ScaleAllSizes(main_scale);
	style.FontScaleDpi = main_scale;

	io.Fonts->AddFontDefault();

	float dpi_scale = main_scale > 0.0f ? main_scale : 1.0f;

	ImFontConfig font_cfg_tahoma;
	// rawData is a static embedded array (ext/font/tahoma.h) - NOT owned by
	// the atlas. Without this, ImFontAtlas::ClearFonts free()s a global
	// (ASan: "attempting free on address which was not malloc()-ed").
	font_cfg_tahoma.FontDataOwnedByAtlas = false;
	font_cfg_tahoma.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_MonoHinting | ImGuiFreeTypeLoaderFlags_Monochrome;
	font_cfg_tahoma.PixelSnapH = true;
	font_cfg_tahoma.OversampleH = 2;
	font_cfg_tahoma.OversampleV = 1;
	font_cfg_tahoma.RasterizerMultiply = 1.05f;
	font_cfg_tahoma.GlyphOffset = ImVec2(0, 1);
	esp_font_tahoma = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(static_cast<const void*>(rawData)), sizeof(rawData), font_config::tahoma::font_size / dpi_scale, &font_cfg_tahoma, nullptr);

	ImFontConfig font_cfg_sp7;
	font_cfg_sp7.FontDataOwnedByAtlas = false; // static embedded array (ext/font/sp7.h)
	font_cfg_sp7.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_ForceAutoHint;
	font_cfg_sp7.GlyphOffset = ImVec2(0, 1);
	esp_font_sp7 = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(static_cast<const void*>(font_sp7)), font_sp7_size, font_config::sp7::font_size / dpi_scale, &font_cfg_sp7, nullptr);

	ImFontConfig font_cfg_arial;
	font_cfg_arial.FontDataOwnedByAtlas = false; // static embedded array (ext/font/arial.h)
	font_cfg_arial.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_ForceAutoHint;
	font_cfg_arial.GlyphOffset = ImVec2(0, 1);
	esp_font_arial = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(static_cast<const void*>(font_arial)), font_arial_size, font_config::arial::font_size / dpi_scale, &font_cfg_arial, nullptr);

	if (settings::visuals::esp_font == 0)
		esp_font = esp_font_tahoma;
	else if (settings::visuals::esp_font == 1)
		esp_font = esp_font_sp7;
	else
		esp_font = esp_font_arial;

	if (!ImGui_ImplWin32_Init(detail->window))
	{
		return false;
	}

	if (!detail->device || !detail->device_context)
	{
		return false;
	}

	if (!ImGui_ImplDX11_Init(detail->device, detail->device_context))
	{
		return false;
	}

	imgui_initialized = true;

	if (detail->device && detail->device_context)
	{
		g_avatar_manager = std::make_unique<AvatarManager>(detail->device, detail->device_context);
	}

	return true;
}

void render_t::destroy_device()
{
	if (detail->render_target_view) { detail->render_target_view->Release(); detail->render_target_view = nullptr; }
	if (detail->swap_chain) { detail->swap_chain->Release(); detail->swap_chain = nullptr; }
	if (detail->device_context) { detail->device_context->Release(); detail->device_context = nullptr; }
	if (detail->device) { detail->device->Release(); detail->device = nullptr; }
}

void render_t::destroy_window()
{
	if (detail->window)
	{
		DestroyWindow(detail->window);
		detail->window = nullptr;
	}

	if (detail->window_class.lpszClassName && detail->window_class.hInstance)
		UnregisterClassA(detail->window_class.lpszClassName, detail->window_class.hInstance);

	if (detail->icon_large)
	{
		DestroyIcon(detail->icon_large);
		detail->icon_large = nullptr;
	}

	if (detail->icon_small)
	{
		DestroyIcon(detail->icon_small);
		detail->icon_small = nullptr;
	}
}

void render_t::destroy_imgui()
{
	if (!imgui_initialized) return;
	ImGui_ImplDX11_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();
	imgui_initialized = false;
}

void render_t::start_render()
{
	MSG msg;
	while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
	{
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}


	// Streamproof toggle: apply window display affinity only on change.
	{
		static bool last_streamproof = settings::menu::streamproof;
		if (settings::menu::streamproof != last_streamproof)
		{
			last_streamproof = settings::menu::streamproof;
			apply_streamproof_affinity(detail->window, last_streamproof);
		}
	}

	// Follow the Roblox window before the frame starts so ImGui sees the
	// correct display size and the overlay stays confined to the game.
	update_bounds();

	ImGui_ImplDX11_NewFrame();
	ImGui_ImplWin32_NewFrame();
	ImGui::NewFrame();

	Menu::HandlePanicKey();

	esp_font = (settings::visuals::esp_font == 0) ? esp_font_tahoma : esp_font_sp7;

	if (GetAsyncKeyState(settings::menu::menu_keybind) & 1)
	{
		running = !running;
		// NOACTIVATE in both states now: opening the menu must NOT steal
		// keyboard focus (game WASD keeps working; mouse still reaches
		// ImGui). Text entry lifts NOACTIVATE via the machine below.
		apply_window_style(detail->text_input_active);

		if (!running)
		{
			// Hand focus back to the game when the menu closes, but only if
			// the overlay itself was focused and the game is still on screen.
			HWND roblox = game::get_roblox_window();
			if (roblox && IsWindowVisible(roblox) && !IsIconic(roblox)
				&& GetForegroundWindow() == detail->window)
				SetForegroundWindow(roblox);
		}

		Menu::m_bMenuVisible = running;
	}

	// Text-input exception state machine (transitions only, no polling spam):
	// clicked a text field -> WantTextInput true -> lift NOACTIVATE +
	// foreground overlay so typing works. WantTextInput false again (Esc /
	// click away) while menu still open -> restore NOACTIVATE + return
	// foreground to Roblox so WASD works without clicking the game.
	{
		const bool want_text = ImGui::GetIO().WantTextInput;
		if (want_text != detail->want_text_input)
		{
			detail->want_text_input = want_text;
			detail->text_input_active = want_text && running;
			apply_window_style(detail->text_input_active);
			if (detail->text_input_active)
			{
				SetForegroundWindow(detail->window);
			}
			else if (running)
			{
				HWND roblox = game::get_roblox_window();
				if (roblox && IsWindowVisible(roblox) && !IsIconic(roblox))
					SetForegroundWindow(roblox);
			}
		}
	}

	// In-game leaderboard spectate + shared spectate maintenance. Same
	// (main) thread as the menu, so spectate state has a single writer at
	// any time: menu open -> Players window; menu closed -> here.
	leaderboard::tick(running);
	game::spectate_maintain();
}

void render_t::end_render()
{
	ImGui::Render();

	float clear_color[4]{ 0, 0, 0, 0 };
	if (detail->render_target_view && detail->device_context)
	{
		detail->device_context->OMSetRenderTargets(1, &detail->render_target_view, nullptr);
		detail->device_context->ClearRenderTargetView(detail->render_target_view, clear_color);
		ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
	}
	else if (detail->device_context)
	{
		detail->device_context->OMSetRenderTargets(0, nullptr, nullptr);
	}

	// A lost device is recreated between frames (throttled inside).
	if (detail->device_lost)
	{
		recover_device();
		return;
	}

	// Never Present with no/invalid target: bounds_valid is false while
	// Roblox is hidden/minimized or a resize is still retrying, and
	// Presenting then only earns DXGI_STATUS_OCCLUDED / INVALID_CALL spin.
	if (!detail->swap_chain || !detail->bounds_valid)
		return;

	const HRESULT presented = detail->swap_chain->Present(0, 0);
	if (presented == DXGI_STATUS_OCCLUDED)
	{
		// Occluded (alt-tabbed behind a fullscreen app, minimized, ...):
		// nothing to show; back off instead of busy Presenting.
		std::this_thread::sleep_for(std::chrono::milliseconds(16));
	}
	else if (presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET
		|| presented == DXGI_ERROR_DEVICE_HUNG)
	{
		std::printf("[overlay] Present failed (0x%08lx); device will be recreated\n",
			static_cast<unsigned long>(presented));
		detail->device_lost = true;
	}
}

void render_t::recover_device()
{
	static auto next_attempt = std::chrono::steady_clock::time_point{};
	const auto now = std::chrono::steady_clock::now();
	if (now < next_attempt)
		return;
	next_attempt = now + std::chrono::milliseconds(500);

	std::printf("[overlay] recreating D3D11 device...\n");

	// Drop everything that holds device/context pointers first: the avatar
	// manager owns refs, other holders keep device refs.
	if (g_avatar_manager)
		g_avatar_manager.reset();

	if (imgui_initialized)
	{
		ImGui_ImplDX11_Shutdown();
		imgui_initialized = false;
	}

	destroy_device();
	detail->bounds_valid = false;
	detail->bounds_x = -1;
	detail->bounds_y = -1;
	detail->bounds_w = 0;
	detail->bounds_h = 0;

	if (!create_device(false))
	{
		// device_lost stays set; end_render retries via the throttle above.
		std::printf("[overlay] device recreation failed; will retry\n");
		return;
	}

	if (!ImGui_ImplDX11_Init(detail->device, detail->device_context))
	{
		std::printf("[overlay] ImGui DX11 backend re-init failed; will retry\n");
		destroy_device();
		return;
	}
	imgui_initialized = true;

	g_avatar_manager = std::make_unique<AvatarManager>(detail->device, detail->device_context);

	detail->device_lost = false;
	std::printf("[overlay] device recreated\n");
}

void render_t::render_menu()
{
	Menu::DrawMenu();
}

std::unique_ptr<AvatarManager> g_avatar_manager = nullptr;

void render_t::render_visuals()
{
	if (g_avatar_manager)
	{
		g_avatar_manager->update();
	}
	esp::run();
	deepwoken::draw_hitbox_overlay();
	modnotifier::draw_toasts();

}