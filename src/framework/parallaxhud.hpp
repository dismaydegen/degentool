#pragma once

// IW7-style HUD parallax: the HUD sways with the view (turning, camera
// animation, speed changes and view bob). Client-only, drawing only.
namespace iw4::parallaxhud
{
    // Menu-facing settings (saved in the tool's .ini). Frame() copies them into
    // the cg_hudParallax* dvars every frame, so the menu is the source of truth.
    struct Settings
    {
        bool enabled = false;
        bool menus = true;        // move the menu-driven HUD (ammo, minimap, killstreaks)
        bool hudElems = true;     // move script HUD elements
        bool unanchored = false;  // also move fullscreen / unscaled items
        bool ignore = true;       // keep hit markers and scavenger icons still

        float scale = 0.75f;
        float smoothing = 7.0f;
        float maxPitch = 4.5f;
        float maxYaw = 4.5f;
        float viewRate = -0.12f;
        float animRate = -1.5f;
        float bobPitch = 0.25f;
        float bobYaw = 0.1f;
        float linearForward = 0.0f;
        float linearSide = 0.0f;
        float linearUp = 1.0f;
        float linearMax = 40.0f;
        float linearDecay = 0.3f;
        float snapDistance = 128.0f;
        float snapAngle = 30.0f;
    };

    inline Settings settings;

    // Main thread, once, after iw4::InitBase (hooks::Setup). Checks every call
    // site and patches nothing unless all of them match this build.
    void Install();
    // Engine thread, every frame (Com_Frame hook): registers the dvars once,
    // then pushes `settings` into them.
    void Frame();

    bool IsInstalled();
}
