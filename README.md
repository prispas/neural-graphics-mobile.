# NEURAL GRAPHICS MOBILE v0.2.0

Geode mod for Geometry Dash Android (arm64). After each frame is drawn, it copies
the screen, runs a GLSL ES 1.00 fragment shader (FXAA -> adaptive sharpen -> bloom ->
color grade -> vignette) and draws the result back.

**Status:** written without access to the Geode SDK, so it has not been compiled or
tested on a device yet. If the build fails, send the Actions log.

## Build (no PC needed)
1. Push this folder to a GitHub repo.
2. Actions -> "Build Geode Mod" -> Run workflow.
3. Download "Build Output" -> `.geode` file.
4. Copy to `/storage/emulated/0/Android/media/com.geode.launcher/game/geode/mods/`

## Local build
`geode build -p android64` with the Geode SDK + Android NDK installed.

## Notes
- Not DLSS: no AI upscaling, no motion vectors. It is a screen-space filter stack.
- If the shader fails to compile on your GPU, the mod logs the error and turns itself off.
- Cost: one full-screen copy + one full-screen shader pass per frame.
