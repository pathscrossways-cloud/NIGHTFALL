#pragma once

#include <d3d11.h>

namespace splash
{
    // Loads the startup playlist from the configured folder. Safe to call even
    // when Media Foundation or the asset folder is unavailable: a procedural
    // fallback splash is drawn instead.
    bool initialize(ID3D11Device* device, ID3D11DeviceContext* context);

    // Advances playback and uploads the newest decoded video frame.
    void update();

    // Draws the splash using the current ImGui frame.
    void draw();

    // Starts the playlist again from the beginning (used by the Settings page).
    void replay();

    // Fades out early. The next update() completes the cleanup.
    void skip();

    bool active();
    bool available();

    void open_folder();
    void shutdown();
}
