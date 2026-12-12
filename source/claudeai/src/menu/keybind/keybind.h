#pragma once
#include <windows.h>
#include <string>
#include <imgui.h>

namespace keybind
{
	enum class activation_mode
	{
		toggle,
		hold,
		always
	};

	struct keybind_t
	{
		int key = 0;
		activation_mode mode = activation_mode::hold;
		bool state = false;
		bool was_pressed = false;
	};

	struct key_data_t
	{
		const char* name;
		int value;
	};

	extern key_data_t key_names[];
	extern int key_count;

	const char* get_key_name(int key);
	bool keybind_selector(const char* label, int* key, int* activation_mode = nullptr, const ImVec2& size_arg = ImVec2(0, 0));
	bool is_active(keybind_t& kb);
	// Rising-edge press query (game-focus gated exactly like is_active's
	// toggle branch): true exactly once per physical press, key repeat
	// ignored via kb.was_pressed. Used by Fly/Speed/Noclip threads to flip
	// the settings enabled flag itself (single source of truth shared
	// with the menu checkbox) instead of gating on an internal kb.state.
	bool consumed_press(keybind_t& kb);
	ImGuiKey vk_to_imgui_key(int vk);
	int imgui_key_to_vk(ImGuiKey key);
}
