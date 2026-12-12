#pragma once
#include <memory>
#include <vector>
#include <string>

#include <d3d11.h>

#include <imgui/imgui.h>
#include <imgui/backends/imgui_impl_dx11.h>
#include <imgui/backends/imgui_impl_win32.h>

class AvatarManager;

inline ImFont* esp_font = nullptr;
inline ImFont* esp_font_tahoma = nullptr;
inline ImFont* esp_font_sp7 = nullptr;
inline ImFont* esp_font_arial = nullptr;

struct detail_t {
	HWND window = nullptr;
	WNDCLASSEX window_class = {};
	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* device_context = nullptr;
	ID3D11RenderTargetView* render_target_view = nullptr;
	IDXGISwapChain* swap_chain = nullptr;
	HICON icon_large = nullptr;
	HICON icon_small = nullptr;
	std::string window_class_name = "NIGHTFALL";
	std::string window_title = "NIGHTFALL";

	// Bounds of the overlay, kept in sync with the Roblox client area so the
	// overlay never covers the rest of the desktop.
	int bounds_x = -1;
	int bounds_y = -1;
	int bounds_w = 0;
	int bounds_h = 0;
	bool bounds_valid = false;
	bool click_through = true;
	// Text-input activation state machine (render.cpp): true while ImGui
	// wants text input, during which WS_EX_NOACTIVATE is temporarily lifted.
	bool want_text_input = false;
	bool text_input_active = false;
	// Set when Present reports DEVICE_REMOVED/RESET/HUNG; end_render then
	// recreates the device (see render_t::recover_device).
	bool device_lost = false;
};

class render_t {
public:
	render_t();
	~render_t();

	bool running = false;

	void start_render();
	void render_menu();
	void render_visuals();
	void end_render();

	// Repositions/resizes the overlay to match the Roblox client area. Returns
	// false when there is no valid target (Roblox closed or minimized).
	bool update_bounds();
	// Toggles click-through and topmost state based on menu visibility.
	// WS_EX_NOACTIVATE is always present unless allow_activation (text
	// input exception), so the overlay never steals keyboard focus.
	void apply_window_style(bool allow_activation = false);

	bool create_device(bool show_error = true);
	bool create_window();
	bool create_imgui();

	std::unique_ptr<detail_t> detail = std::make_unique<detail_t>();
private:
	void destroy_device();
	void destroy_window();
	void destroy_imgui();
	// Recreates swap chain + D3D11 device + ImGui DX11 backend after
	// DEVICE_REMOVED/RESET/HUNG from Present. Render-thread only.
	void recover_device();
};

inline std::unique_ptr<render_t> render = std::make_unique<render_t>();

extern std::unique_ptr<AvatarManager> g_avatar_manager;