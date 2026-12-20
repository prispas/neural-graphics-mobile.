#pragma once

// NEURAL GRAPHICS MOBILE - screen-space post-processing pass.
// Runs once per frame, after the game has finished drawing the scene.
namespace ngm {
    // Re-read the mod settings (cheap; called every ~30 frames internally).
    void refreshSettings();
    // Copy the finished frame, run the post-processing shader, draw it back.
    void render();
}
