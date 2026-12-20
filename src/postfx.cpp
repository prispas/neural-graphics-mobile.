#include "postfx.hpp"
#include <Geode/Geode.hpp>

using namespace geode::prelude;

#ifndef GEODE_IS_ANDROID

namespace ngm {
    void refreshSettings() {}
    void render() {
        static bool warned = false;
        if (!warned) {
            warned = true;
            log::warn("NEURAL GRAPHICS MOBILE only supports Android; effects are disabled.");
        }
    }
}

#else

#include <GLES2/gl2.h>
#include <EGL/egl.h>
#include <algorithm>
#include <string>

namespace ngm {

namespace {

enum class Profile { Performance, Balanced, Cinematic, Ultra };

struct Config {
    bool enabled = true;
    bool fxaa = true;
    bool sharpen = true;
    bool bloom = true;
    bool grade = true;
    bool vignette = true;
    float sharpness = 0.55f;
    float bloomIntensity = 0.45f;
    Profile profile = Profile::Balanced;
};

struct ProfileParams {
    int bloomTaps;      // 0 = bloom unavailable in this profile
    float bloomRadius;  // pixels at 1080p
    float contrast;
    float saturation;
    float vignette;
};

ProfileParams paramsFor(Profile p) {
    switch (p) {
        case Profile::Performance: return {0, 0.f, 1.04f, 1.06f, 0.00f};
        case Profile::Balanced:    return {8, 16.f, 1.06f, 1.10f, 0.15f};
        case Profile::Cinematic:   return {16, 26.f, 1.10f, 1.14f, 0.30f};
        case Profile::Ultra:       return {24, 34.f, 1.10f, 1.16f, 0.28f};
    }
    return {8, 16.f, 1.06f, 1.10f, 0.15f};
}

Config g_cfg;
unsigned g_frame = 0;
bool g_failed = false;

// GL objects (owned by the current EGL context)
EGLContext g_ctx = EGL_NO_CONTEXT;
GLuint g_prog = 0;
GLuint g_tex = 0;
int g_texW = 0, g_texH = 0;
unsigned g_progKey = 0xFFFFFFFFu;

struct Uniforms {
    GLint tex = -1, texel = -1, sharp = -1, bloom = -1, bloomRadius = -1;
    GLint exposure = -1, contrast = -1, saturation = -1, vignette = -1;
} g_u;

const GLfloat kQuad[8] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};

const char* kVert = R"GLSL(
attribute vec2 a_pos;
varying vec2 v_uv;
void main() {
    v_uv = a_pos * 0.5 + 0.5;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

const char* kFrag = R"GLSL(
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif

varying vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_texel;
uniform float u_sharp;
uniform float u_bloom;
uniform float u_bloomRadius;
uniform float u_exposure;
uniform float u_contrast;
uniform float u_saturation;
uniform float u_vignette;

const vec3 LUMA = vec3(0.299, 0.587, 0.114);

vec3 tap(vec2 uv) { return texture2D(u_tex, uv).rgb; }

#ifdef NGM_FXAA
vec3 fxaa(vec2 uv) {
    vec3 rgbNW = tap(uv + vec2(-1.0, -1.0) * u_texel);
    vec3 rgbNE = tap(uv + vec2( 1.0, -1.0) * u_texel);
    vec3 rgbSW = tap(uv + vec2(-1.0,  1.0) * u_texel);
    vec3 rgbSE = tap(uv + vec2( 1.0,  1.0) * u_texel);
    vec3 rgbM  = tap(uv);
    float lNW = dot(rgbNW, LUMA);
    float lNE = dot(rgbNE, LUMA);
    float lSW = dot(rgbSW, LUMA);
    float lSE = dot(rgbSE, LUMA);
    float lM  = dot(rgbM,  LUMA);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    vec2 dir;
    dir.x = -((lNW + lNE) - (lSW + lSE));
    dir.y =  ((lNW + lSW) - (lNE + lSE));
    float dirReduce = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = min(vec2(6.0), max(vec2(-6.0), dir * rcpDirMin)) * u_texel;
    vec3 rgbA = 0.5 * (tap(uv + dir * (1.0 / 3.0 - 0.5)) + tap(uv + dir * (2.0 / 3.0 - 0.5)));
    vec3 rgbB = rgbA * 0.5 + 0.25 * (tap(uv + dir * -0.5) + tap(uv + dir * 0.5));
    float lB = dot(rgbB, LUMA);
    return (lB < lMin || lB > lMax) ? rgbA : rgbB;
}
#endif

void main() {
    vec2 uv = v_uv;

#ifdef NGM_FXAA
    vec3 col = fxaa(uv);
#else
    vec3 col = tap(uv);
#endif

#ifdef NGM_SHARPEN
    {
        // Contrast-adaptive sharpen (cross pattern): sharpens flat edges,
        // backs off where contrast is already high to avoid halos.
        vec3 b = tap(uv + vec2(0.0, -u_texel.y));
        vec3 d = tap(uv + vec2(-u_texel.x, 0.0));
        vec3 f = tap(uv + vec2( u_texel.x, 0.0));
        vec3 h = tap(uv + vec2(0.0,  u_texel.y));
        vec3 mn = min(min(min(b, d), min(f, h)), col);
        vec3 mx = max(max(max(b, d), max(f, h)), col);
        vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(0.001)), 0.0, 1.0);
        amp = sqrt(amp);
        float peak = -1.0 / mix(8.0, 5.0, u_sharp);
        vec3 w = amp * peak;
        col = clamp((col + (b + d + f + h) * w) / (1.0 + 4.0 * w), 0.0, 1.0);
    }
#endif

#ifdef NGM_BLOOM
    {
        // Golden-angle spiral gather of bright pixels -> soft glow.
        mat2 rot = mat2(-0.737277, 0.675590, -0.675590, -0.737277);
        vec2 dir = vec2(1.0, 0.0);
        vec3 acc = vec3(0.0);
        for (int i = 0; i < NGM_BLOOM_TAPS; i++) {
            float r = sqrt((float(i) + 0.5) / float(NGM_BLOOM_TAPS));
            vec3 s = tap(uv + dir * (r * u_bloomRadius) * u_texel);
            float l = max(max(s.r, s.g), s.b);
            acc += s * smoothstep(0.55, 1.0, l);
            dir = rot * dir;
        }
        col += acc / float(NGM_BLOOM_TAPS) * u_bloom * 4.0;
    }
#endif

#ifdef NGM_GRADE
    {
        vec3 x = col * u_exposure;
        x = (x - 0.5) * u_contrast + 0.5;
        float l = dot(x, LUMA);
        x = clamp(mix(vec3(l), x, u_saturation), 0.0, 1.0);
        // Gentle S-curve: deeper blacks, brighter highlights, flat colors stay intact.
        col = mix(x, x * x * (3.0 - 2.0 * x), 0.35);
    }
#endif

#ifdef NGM_VIGNETTE
    {
        float v = smoothstep(0.35, 0.95, length(uv - 0.5) * 1.4142);
        col *= 1.0 - u_vignette * v;
    }
#endif

    gl_FragColor = vec4(clamp(col, 0.0, 1.0), 1.0);
}
)GLSL";

GLuint compileShader(GLenum type, const char* const* srcs, GLsizei count) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, count, srcs, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[1024] = {0};
        glGetShaderInfoLog(s, sizeof(buf) - 1, nullptr, buf);
        log::error("NGM: shader compile failed: {}", buf);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool buildProgram(unsigned key, bool fxaa, bool sharpen, bool bloom, bool grade, bool vignette, int taps) {
    std::string defs;
    if (fxaa) defs += "#define NGM_FXAA\n";
    if (sharpen) defs += "#define NGM_SHARPEN\n";
    if (bloom) defs += "#define NGM_BLOOM\n";
    if (grade) defs += "#define NGM_GRADE\n";
    if (vignette) defs += "#define NGM_VIGNETTE\n";
    defs += "#define NGM_BLOOM_TAPS " + std::to_string(std::max(taps, 1)) + "\n";

    const char* vsrc[1] = {kVert};
    const char* fsrc[2] = {defs.c_str(), kFrag};

    GLuint vs = compileShader(GL_VERTEX_SHADER, vsrc, 1);
    GLuint fs = vs ? compileShader(GL_FRAGMENT_SHADER, fsrc, 2) : 0;
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }

    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "a_pos");
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[1024] = {0};
        glGetProgramInfoLog(p, sizeof(buf) - 1, nullptr, buf);
        log::error("NGM: program link failed: {}", buf);
        glDeleteProgram(p);
        return false;
    }

    if (g_prog) glDeleteProgram(g_prog);
    g_prog = p;
    g_progKey = key;
    g_u.tex = glGetUniformLocation(p, "u_tex");
    g_u.texel = glGetUniformLocation(p, "u_texel");
    g_u.sharp = glGetUniformLocation(p, "u_sharp");
    g_u.bloom = glGetUniformLocation(p, "u_bloom");
    g_u.bloomRadius = glGetUniformLocation(p, "u_bloomRadius");
    g_u.exposure = glGetUniformLocation(p, "u_exposure");
    g_u.contrast = glGetUniformLocation(p, "u_contrast");
    g_u.saturation = glGetUniformLocation(p, "u_saturation");
    g_u.vignette = glGetUniformLocation(p, "u_vignette");
    return true;
}

void setCap(GLenum cap, bool on) {
    if (on) glEnable(cap); else glDisable(cap);
}

} // namespace

void refreshSettings() {
    auto* m = Mod::get();
    g_cfg.enabled = m->getSettingValue<bool>("enabled");
    g_cfg.fxaa = m->getSettingValue<bool>("fxaa");
    g_cfg.sharpen = m->getSettingValue<bool>("sharpen");
    g_cfg.bloom = m->getSettingValue<bool>("bloom");
    g_cfg.grade = m->getSettingValue<bool>("color-grading");
    g_cfg.vignette = m->getSettingValue<bool>("vignette");
    g_cfg.sharpness = std::clamp(static_cast<float>(m->getSettingValue<double>("sharpness")), 0.f, 1.f);
    g_cfg.bloomIntensity = std::clamp(static_cast<float>(m->getSettingValue<double>("bloom-intensity")), 0.f, 2.f);

    auto prof = m->getSettingValue<std::string>("profile");
    if (prof == "performance") g_cfg.profile = Profile::Performance;
    else if (prof == "cinematic") g_cfg.profile = Profile::Cinematic;
    else if (prof == "ultra") g_cfg.profile = Profile::Ultra;
    else g_cfg.profile = Profile::Balanced;
}

void render() {
    if (g_failed) return;
    if ((g_frame++ % 30u) == 0u) refreshSettings();
    if (!g_cfg.enabled) return;

    EGLContext cur = eglGetCurrentContext();
    if (cur == EGL_NO_CONTEXT) return;
    if (cur != g_ctx) {
        // New GL context (first frame, or the app was suspended/resumed):
        // old handles are gone, so forget them and rebuild.
        g_ctx = cur;
        g_prog = 0;
        g_tex = 0;
        g_texW = g_texH = 0;
        g_progKey = 0xFFFFFFFFu;
    }

    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] < 32 || vp[3] < 32) return;

    const ProfileParams pp = paramsFor(g_cfg.profile);
    const bool bloomOn = g_cfg.bloom && pp.bloomTaps > 0;
    const unsigned key = (g_cfg.fxaa ? 1u : 0u) | (g_cfg.sharpen ? 2u : 0u) | (bloomOn ? 4u : 0u) |
                         (g_cfg.grade ? 8u : 0u) | (g_cfg.vignette ? 16u : 0u) |
                         (static_cast<unsigned>(pp.bloomTaps) << 8);

    if (g_progKey != key) {
        if (!buildProgram(key, g_cfg.fxaa, g_cfg.sharpen, bloomOn, g_cfg.grade, g_cfg.vignette, pp.bloomTaps)) {
            log::error("NGM: disabling post-processing (shader build failed).");
            g_failed = true;
            return;
        }
    }

    // ---- save the GL state we are going to touch -------------------------
    GLint prevProg = 0, prevActive = GL_TEXTURE0, prevTex0 = 0, prevArrayBuf = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevArrayBuf);
    if (prevActive != GL_TEXTURE0) glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex0);

    const bool wasBlend = glIsEnabled(GL_BLEND);
    const bool wasDepth = glIsEnabled(GL_DEPTH_TEST);
    const bool wasStencil = glIsEnabled(GL_STENCIL_TEST);
    const bool wasScissor = glIsEnabled(GL_SCISSOR_TEST);
    const bool wasCull = glIsEnabled(GL_CULL_FACE);
    GLboolean colorMask[4];
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);

    GLint attribOn[8] = {0};
    for (GLuint i = 0; i < 8; ++i) {
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribOn[i]);
    }

    // ---- copy the finished frame into our texture -------------------------
    if (!g_tex) {
        glGenTextures(1, &g_tex);
        glBindTexture(GL_TEXTURE_2D, g_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, g_tex);
    }
    if (g_texW != vp[2] || g_texH != vp[3]) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, vp[2], vp[3], 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        g_texW = vp[2];
        g_texH = vp[3];
    }
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);

    // ---- draw the processed frame back ------------------------------------
    setCap(GL_BLEND, false);
    setCap(GL_DEPTH_TEST, false);
    setCap(GL_STENCIL_TEST, false);
    setCap(GL_SCISSOR_TEST, false);
    setCap(GL_CULL_FACE, false);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    glUseProgram(g_prog);
    glUniform1i(g_u.tex, 0);
    glUniform2f(g_u.texel, 1.f / static_cast<float>(vp[2]), 1.f / static_cast<float>(vp[3]));
    glUniform1f(g_u.sharp, g_cfg.sharpness);
    glUniform1f(g_u.bloom, g_cfg.bloomIntensity);
    glUniform1f(g_u.bloomRadius, pp.bloomRadius * (static_cast<float>(std::min(vp[2], vp[3])) / 1080.f));
    glUniform1f(g_u.exposure, 1.0f);
    glUniform1f(g_u.contrast, pp.contrast);
    glUniform1f(g_u.saturation, pp.saturation);
    glUniform1f(g_u.vignette, pp.vignette);

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (GLuint i = 1; i < 8; ++i) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kQuad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    // ---- restore -----------------------------------------------------------
    for (GLuint i = 0; i < 8; ++i) {
        if (attribOn[i]) glEnableVertexAttribArray(i); else glDisableVertexAttribArray(i);
    }
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevArrayBuf));
    glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    setCap(GL_BLEND, wasBlend);
    setCap(GL_DEPTH_TEST, wasDepth);
    setCap(GL_STENCIL_TEST, wasStencil);
    setCap(GL_SCISSOR_TEST, wasScissor);
    setCap(GL_CULL_FACE, wasCull);
    glUseProgram(static_cast<GLuint>(prevProg));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex0));
    glActiveTexture(static_cast<GLenum>(prevActive));
}

} // namespace ngm

#endif // GEODE_IS_ANDROID
