#include <thread>
#include <windows.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <sdk/sdk.h>
#include <game/game.h>
#include <cache/cache.h>
#include <render/render.h>
#include <settings.h>
#include <features/movement/movement.h>
#include <features/movement/noclip/noclip.h>
#include <features/exploits/headless/headless.h>
#include <features/exploits/korblox/korblox.h>
#include "../src/menu/menu.h"
#include <game/rescan/rescan.h>
#include <gamesupport/gamesupport.h>
#include <features/deepwoken/deepwoken.h>
#include <sdk/math/math.h>
#include <iostream>
#include <string>
#include <chrono>
#include "json.hpp"

using json = nlohmann::json;

namespace {
    bool should_render_ui() {
        HWND hwnd = GetForegroundWindow();
        HWND roblox_window = game::get_roblox_window();
        HWND overlay_window = render->detail->window;

        if (roblox_window != nullptr && IsWindow(roblox_window)) {
            return (hwnd == roblox_window || hwnd == overlay_window);
        }
        return true;
    }
}
