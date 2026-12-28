/* ACID WARP (c)Copyright 1992, 1993 by Noah Spurrier
 * All Rights reserved. Private Proprietary Source Code by Noah Spurrier
 * Ported to Linux by Steven Wills
 * WebGL/Emscripten port
 */

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL2/SDL.h>
#include <sys/time.h>
#include <math.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include <GLES3/gl3.h>
#include "fractal_shaders.h"
#endif

#include "../acidwarp/warp_text.h"
#include "../acidwarp/handy.h"
#include "../acidwarp/acidwarp.h"
#include "../acidwarp/lut.h"
#include "../acidwarp/bit_map.h"
#include "../acidwarp/image.h"
#include "../acidwarp/palinit.h"
#include "../acidwarp/rolnfade.h"
#include "worlds.h"
#include "quality.h"

// Forward declarations
void restoreOldVideoMode(void);
void main_loop_iteration(void);

// Modern input state
int paused = 0;
int locked = 0;
int modern_mode = 0;  // 0 = classic (original patterns), 1 = modern (RGB effects)
int current_modern_effect = 0;
#define NUM_MODERN_EFFECTS (FIRST_WORLD + NUM_WORLDS)
#define NUM_SOFTWARE_EFFECTS 6  /* effects 0-5 also run without WebGL */
#define FIRST_WORLD 7           /* from here on: the 3D worlds, in World order */
static const char *const effect_names[NUM_MODERN_EFFECTS] = {
    "Plasma", "Tunnel", "Rings", "Swirl", "Mandelbrot", "Burning Ship", "Julia",
    "Apollonian", "Mandelbulb", "Mandelbox", "Menger Sponge", "Puzzle Box", "Quaternion Julia"
};
#define MANDELBROT_ORBIT_LENGTH 384
static const double mandelbrot_zoom_limits[] = {200.0, 1000.0, 10000.0};
static int mandelbrot_depth = 0;
static Uint32 effect_time_base = 0;  // For animated effects
static Uint32 pause_started = 0;
static int use_mandelbrot_perturbation = 1;

typedef struct {
    double center_x, center_y, zoom;
    int max_iter;
} MandelbrotCamera;

static double mandelbrot_smoothstep(double x) {
    x = fmax(0.0, fmin(1.0, x));
    return x * x * (3.0 - 2.0 * x);
}

static MandelbrotCamera mandelbrot_camera(Uint32 elapsed_ms) {
    const double target_x = -0.7436438870371587;
    const double target_y = 0.1318259042053120;
    double t = (elapsed_ms % 54000) * 0.001;
    double depth = t < 42.0 ? mandelbrot_smoothstep(t / 42.0) : mandelbrot_smoothstep((54.0 - t) / 12.0);
    double log_zoom = depth * log(mandelbrot_zoom_limits[mandelbrot_depth]);
    double approach = mandelbrot_smoothstep(log_zoom / log(12.0));
    MandelbrotCamera camera = {
        -0.5 + (target_x + 0.5) * approach,
        target_y * approach,
        exp(log_zoom),
        120 + (int)(60.0 * log_zoom / log(10.0))
    };
    return camera;
}

static Flight flight;
static double world_fade = 1.0;   /* 0 = black, 1 = fully visible */
static double world_seconds = 0;  /* time spent in the current world */
static int fading_out = 0;
static int touring = 0;           /* drift from world to world */
static int arrows_fly = 0;        /* arrow keys steer instead of changing effect */
static int steering = 0;          /* a finger or mouse is steering */
static double steer_x = 0, steer_y = 0;

static int in_world(void) { return modern_mode && current_modern_effect >= FIRST_WORLD; }

#ifdef __EMSCRIPTEN__
EM_JS(void, show_message, (const char *text), {
    if (window["acidwarpMessage"]) window["acidwarpMessage"](UTF8ToString(text));
});
#else
static void show_message(const char *text) { printf("%s\n", text); }
#endif

static void restart_effect(void) {
    memset(&flight, 0, sizeof(flight));
    world_seconds = 0;
    effect_time_base = SDL_GetTicks();
    if (paused) pause_started = effect_time_base;
}

static int mandelbrot_reference_orbit(MandelbrotCamera camera, float orbit[MANDELBROT_ORBIT_LENGTH][4]) {
    double x = 0.0, y = 0.0;
    for (int i = 0; i < camera.max_iter; ++i) {
        double next_x = x * x - y * y + camera.center_x;
        double next_y = 2.0 * x * y + camera.center_y;
        orbit[i][0] = (float)x;
        orbit[i][1] = (float)y;
        orbit[i][2] = (float)next_x;
        orbit[i][3] = (float)next_y;
        x = next_x;
        y = next_y;
        if (!isfinite(x) || !isfinite(y) || (x * x + y * y > 4.0 && i + 1 < camera.max_iter)) return 0;
    }
    return 1;
}

// Classic mode frame timing - original uses usleep(30000) = 30ms between frames
// At 60fps we get ~16.6ms per frame, so we skip frames to match original speed
static Uint32 last_classic_frame_time = 0;
#define CLASSIC_FRAME_DELAY_MS 30  // Match original 30ms delay

// WebGL shader state
#ifdef __EMSCRIPTEN__
static GLuint gl_vbo = 0;
static int gl_initialized = 0;
static GLuint mandelbrot_perturb_program = 0;
static GLuint mandelbrot_orbit_texture = 0;
static float mandelbrot_orbit[MANDELBROT_ORBIT_LENGTH][4];

// Classic mode texture rendering
static GLuint classic_texture = 0;
static GLuint texture_program = 0;
static GLuint texture_vbo = 0;
static SDL_GLContext sdl_gl_ctx = NULL;

// Vertex shader (WebGL 1.0 / GLSL ES 1.0)
static const char *vertex_shader_v1 = 
    "attribute vec2 position;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "    uv = position * 0.5 + 0.5;\n"
    "    gl_Position = vec4(position, 0.0, 1.0);\n"
    "}\n";

static const char *vertex_shader_src;

// Fragment shaders for each effect (WebGL 1.0 / GLSL ES 1.0)
static const char *frag_plasma_v1 = 
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform float time;\n"
    "uniform vec2 resolution;\n"
    "void main() {\n"
    "    vec2 p = uv * resolution / 100.0;\n"
    "    float t = time;\n"
    "    float v = sin(p.x + t) + sin(p.y + t * 0.7) + sin((p.x + p.y) * 0.5 + t * 0.5) + sin(length(p) * 0.8);\n"
    "    v = (v + 4.0) / 8.0;\n"
    "    vec3 col = vec3(sin(v * 6.28318), sin(v * 6.28318 + 2.094), sin(v * 6.28318 + 4.188)) * 0.5 + 0.5;\n"
    "    gl_FragColor = vec4(col, 1.0);\n"
    "}\n";

static const char *frag_tunnel_v1 = 
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform float time;\n"
    "uniform vec2 resolution;\n"
    "void main() {\n"
    "    vec2 p = (uv - 0.5) * 2.0;\n"
    "    p.x *= resolution.x / resolution.y;\n"
    "    float dist = length(p) + 0.001;\n"
    "    float angle = atan(p.y, p.x) + time * 0.5;\n"  /* Add rotation/twirl */
    "    float depth = 1.0 / dist;\n"
    "    float z = depth + time * 3.0;\n"
    "    float twist = angle + depth * 0.3;\n"  /* Spiral twist based on depth */
    "    float rings = sin(z * 2.0) * 0.5 + 0.5;\n"
    "    float checker = step(0.5, mod(floor(z) + floor(twist * 3.0 / 3.14159), 2.0));\n"
    "    float t = time * 0.2;\n"
    "    float r = sin(z * 0.3 + t + twist) * 0.5 + 0.5;\n"
    "    float g = sin(z * 0.3 + t + twist + 2.0) * 0.5 + 0.5;\n"
    "    float b = sin(z * 0.3 + t + twist + 4.0) * 0.5 + 0.5;\n"
    "    vec3 col = mix(vec3(r, g, b), vec3(b, r, g), checker);\n"
    "    col *= rings * 0.5 + 0.5;\n"
    "    col *= 1.0 - smoothstep(0.0, 0.1, dist) * 0.3;\n"
    "    gl_FragColor = vec4(col, 1.0);\n"
    "}\n";

static const char *frag_rings_v1 = 
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform float time;\n"
    "uniform vec2 resolution;\n"
    "void main() {\n"
    "    vec2 p = (uv - 0.5) * 2.0;\n"
    "    p.x *= resolution.x / resolution.y;\n"
    "    float dist = length(p);\n"
    "    float v = sin(dist * 10.0 - time * 3.0) * 0.5 + 0.5;\n"
    "    gl_FragColor = vec4(v, (1.0 - v) * 0.8, sin(v * 3.14159), 1.0);\n"
    "}\n";

static const char *frag_swirl_v1 = 
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform float time;\n"
    "uniform vec2 resolution;\n"
    "void main() {\n"
    "    vec2 p = (uv - 0.5) * 2.0;\n"
    "    p.x *= resolution.x / resolution.y;\n"
    "    float zoom = exp(mod(time * 0.5, 4.0));\n"  /* Endless zoom */
    "    p *= zoom;\n"
    "    float dist = length(p);\n"
    "    float angle = atan(p.y, p.x);\n"
    "    float spiral = angle + dist * 0.8 - time * 2.0;\n"
    "    float arms = sin(spiral * 5.0) * 0.5 + 0.5;\n"
    "    float t = time * 0.3;\n"
    "    float r = sin(arms * 6.28 + t * 2.3 + dist * 0.5) * 0.5 + 0.5;\n"
    "    float g = sin(arms * 6.28 + t * 3.1 + dist * 0.7 + 2.0) * 0.5 + 0.5;\n"
    "    float b = sin(arms * 6.28 + t * 1.7 + dist * 0.3 + 4.0) * 0.5 + 0.5;\n"
    "    float glow = smoothstep(0.4, 0.6, arms);\n"
    "    gl_FragColor = vec4(r * glow + 0.1, g * glow + 0.05, b * glow + 0.15, 1.0);\n"
    "}\n";

static const char *frag_mandelbrot_v1 = 
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform float time;\n"
    "uniform vec2 resolution;\n"
    "uniform vec2 center;\n"
    "uniform float zoom;\n"
    "uniform int max_iter;\n"
    "void main() {\n"
    "    vec2 p = (uv - 0.5) * 2.0;\n"
    "    p.x *= resolution.x / resolution.y;\n"
    "    vec2 c = center + p * (1.5 / zoom);\n"
    "    vec2 z = vec2(0.0);\n"
    "    int iter = 0;\n"
    "    for (int i = 0; i < 384; i++) {\n"
    "        if (i >= max_iter) break;\n"
    "        z = vec2(z.x * z.x - z.y * z.y, 2.0 * z.x * z.y) + c;\n"
    "        if (dot(z, z) > 4.0) { iter = i + 1; break; }\n"
    "    }\n"
    "    if (iter == 0) { gl_FragColor = vec4(0.015, 0.025, 0.07, 1.0); return; }\n"
    "    float mu = float(iter) + 1.0 - log2(log2(length(z)));\n"
    "    float t = mod(mu * 0.025 + time * 0.045, 1.0);\n"
    "    vec3 a = vec3(0.1, 0.2, 0.8);\n"
    "    vec3 b = vec3(0.9, 0.8, 0.2);\n"
    "    vec3 d = vec3(0.8, 0.1, 0.2);\n"
    "    vec3 color = t < 0.5 ? mix(a, b, t * 2.0) : mix(b, d, (t - 0.5) * 2.0);\n"
    "    gl_FragColor = vec4(color, 1.0);\n"
    "}\n";

static const char *frag_mandelbrot_perturb_v1 =
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform float time;\n"
    "uniform vec2 resolution;\n"
    "uniform float zoom;\n"
    "uniform int max_iter;\n"
    "uniform sampler2D reference_orbit;\n"
    "void main() {\n"
    "    vec2 dc = (uv - 0.5) * 2.0;\n"
    "    dc.x *= resolution.x / resolution.y;\n"
    "    dc *= 1.5 / zoom;\n"
    "    vec2 dz = vec2(0.0);\n"
    "    vec2 z = vec2(0.0);\n"
    "    int iter = 0;\n"
    "    int reference_index = 0;\n"
    "    for (int i = 0; i < 384; i++) {\n"
    "        if (i >= max_iter) break;\n"
    "        vec4 reference = texture2D(reference_orbit, vec2((float(reference_index) + 0.5) / 384.0, 0.5));\n"
    "        dz = vec2(2.0 * (reference.x * dz.x - reference.y * dz.y) + dz.x * dz.x - dz.y * dz.y + dc.x,\n"
    "                  2.0 * (reference.x * dz.y + reference.y * dz.x + dz.x * dz.y) + dc.y);\n"
    "        z = reference.zw + dz;\n"
    "        if (dot(z, z) > 4.0) { iter = i + 1; break; }\n"
    "        reference_index += 1;\n"
    "        if (dot(z, z) < dot(dz, dz)) { dz = z; reference_index = 0; }\n"
    "    }\n"
    "    if (iter == 0) { gl_FragColor = vec4(0.015, 0.025, 0.07, 1.0); return; }\n"
    "    float mu = float(iter) + 1.0 - log2(log2(length(z)));\n"
    "    float t = mod(mu * 0.025 + time * 0.045, 1.0);\n"
    "    vec3 a = vec3(0.1, 0.2, 0.8);\n"
    "    vec3 b = vec3(0.9, 0.8, 0.2);\n"
    "    vec3 d = vec3(0.8, 0.1, 0.2);\n"
    "    vec3 color = t < 0.5 ? mix(a, b, t * 2.0) : mix(b, d, (t - 0.5) * 2.0);\n"
    "    gl_FragColor = vec4(color, 1.0);\n"
    "}\n";

static const char *fragment_shaders[NUM_MODERN_EFFECTS];

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, NULL);
    glCompileShader(shader);
    GLint status;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (!status) {
        char log[512];
        glGetShaderInfoLog(shader, 512, NULL, log);
        printf("Shader compile error: %s\n", log);
    }
    return shader;
}

static GLuint create_program(const char *frag_src) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex_shader_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, frag_src);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

static GLuint shader_programs[NUM_MODERN_EFFECTS];

/* Initialize GL shaders - called after SDL creates the GL context */
static void init_gl_shaders(void) {
    if (gl_initialized) return;
    
    /* Use WebGL 1.0 / GLSL ES 1.0 shaders for maximum compatibility */
    vertex_shader_src = vertex_shader_v1;
    fragment_shaders[0] = frag_plasma_v1;
    fragment_shaders[1] = frag_tunnel_v1;
    fragment_shaders[2] = frag_rings_v1;
    fragment_shaders[3] = frag_swirl_v1;
    fragment_shaders[4] = frag_mandelbrot_v1;
    fragment_shaders[5] = frag_burning_ship_v1;
    fragment_shaders[6] = frag_julia_v1;
    fragment_shaders[FIRST_WORLD + WORLD_APOLLONIAN] = frag_apollonian_v1;
    fragment_shaders[FIRST_WORLD + WORLD_MANDELBULB] = frag_mandelbulb_v1;
    fragment_shaders[FIRST_WORLD + WORLD_MANDELBOX] = frag_mandelbox_v1;
    fragment_shaders[FIRST_WORLD + WORLD_MENGER] = frag_menger_v1;
    fragment_shaders[FIRST_WORLD + WORLD_PUZZLE_BOX] = frag_puzzle_box_v1;
    fragment_shaders[FIRST_WORLD + WORLD_QUATERNION] = frag_quaternion_v1;
    
    if (emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(), "OES_texture_float")) {
        mandelbrot_perturb_program = create_program(frag_mandelbrot_perturb_v1);
        GLint linked = 0;
        glGetProgramiv(mandelbrot_perturb_program, GL_LINK_STATUS, &linked);
        if (linked) {
            glGenTextures(1, &mandelbrot_orbit_texture);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, mandelbrot_orbit_texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, MANDELBROT_ORBIT_LENGTH, 1, 0, GL_RGBA, GL_FLOAT, NULL);
            GLenum texture_error = glGetError();
            if (texture_error != GL_NO_ERROR) {
                printf("Mandelbrot float orbit texture allocation failed: 0x%x\n", texture_error);
                glDeleteTextures(1, &mandelbrot_orbit_texture);
                mandelbrot_orbit_texture = 0;
            }
            glActiveTexture(GL_TEXTURE0);
        }
        if (!linked || !mandelbrot_orbit_texture) {
            if (!linked) {
                char log[512];
                glGetProgramInfoLog(mandelbrot_perturb_program, sizeof(log), NULL, log);
                printf("Mandelbrot perturbation link error: %s\n", log);
            }
            glDeleteProgram(mandelbrot_perturb_program);
            mandelbrot_perturb_program = 0;
        }
    } else {
        printf("Mandelbrot float orbit textures unavailable: OES_texture_float not supported\n");
    }
    printf("Mandelbrot perturbation prototype %s (R toggles comparison)\n", mandelbrot_perturb_program ? "available" : "unavailable: using direct shader");
    
    /* Create fullscreen quad VBO */
    float vertices[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glGenBuffers(1, &gl_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, gl_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    
    gl_initialized = 1;
}

static int upload_mandelbrot_reference(MandelbrotCamera camera) {
    if (!mandelbrot_reference_orbit(camera, mandelbrot_orbit)) return 0;
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, mandelbrot_orbit_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, MANDELBROT_ORBIT_LENGTH, 1, GL_RGBA, GL_FLOAT, mandelbrot_orbit);
    GLenum status = glGetError();
    glActiveTexture(GL_TEXTURE0);
    if (status != GL_NO_ERROR) {
        printf("Mandelbrot orbit upload failed: 0x%x\n", status);
        glDeleteProgram(mandelbrot_perturb_program);
        glDeleteTextures(1, &mandelbrot_orbit_texture);
        mandelbrot_perturb_program = 0;
        mandelbrot_orbit_texture = 0;
    }
    return status == GL_NO_ERROR;
}

#endif

/* Modern RGB effects - render directly to 32-bit buffer */
void effect_plasma(Uint32 *buf, int w, int h, int time_ms) {
    float t = time_ms * 0.001f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float v = sinf(x * 0.05f + t) + sinf(y * 0.05f + t * 0.7f) +
                      sinf((x + y) * 0.03f + t * 0.5f) + sinf(sqrtf(x*x + y*y) * 0.04f);
            v = (v + 4.0f) / 8.0f;  // Normalize to 0-1
            Uint8 r = (Uint8)(sinf(v * 3.14159f * 2.0f) * 127 + 128);
            Uint8 g = (Uint8)(sinf(v * 3.14159f * 2.0f + 2.094f) * 127 + 128);
            Uint8 b = (Uint8)(sinf(v * 3.14159f * 2.0f + 4.188f) * 127 + 128);
            buf[y * w + x] = (0xFFU << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

void effect_tunnel(Uint32 *buf, int w, int h, int time_ms) {
    float t = time_ms * 0.002f;
    float cx = w / 2.0f, cy = h / 2.0f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = x - cx, dy = y - cy;
            float dist = sqrtf(dx*dx + dy*dy) + 0.1f;
            float angle = atan2f(dy, dx);
            /* Use sin/cos of angle directly to avoid discontinuity */
            float depth = 1.0f / dist * 50.0f + t;
            /* Create tunnel texture using angle in a continuous way */
            float u1 = sinf(angle * 8.0f + depth);
            float u2 = cosf(angle * 8.0f + depth);
            float v = (u1 + u2) * 0.25f + 0.5f;
            Uint8 c = (Uint8)(v * 255);
            Uint8 r = c, g = (Uint8)(c * 0.7f), b = (Uint8)(c * 0.5f);
            buf[y * w + x] = (0xFFU << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

void effect_rings(Uint32 *buf, int w, int h, int time_ms) {
    float t = time_ms * 0.003f;
    int cx = w / 2, cy = h / 2;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = x - cx, dy = y - cy;
            float dist = sqrtf(dx*dx + dy*dy);
            float v = sinf(dist * 0.1f - t) * 0.5f + 0.5f;
            Uint8 r = (Uint8)(v * 255);
            Uint8 g = (Uint8)((1.0f - v) * 200);
            Uint8 b = (Uint8)(sinf(v * 3.14159f) * 255);
            buf[y * w + x] = (0xFFU << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

void effect_swirl(Uint32 *buf, int w, int h, int time_ms) {
    float t = time_ms * 0.001f;
    float cx = w / 2.0f, cy = h / 2.0f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = x - cx, dy = y - cy;
            float dist = sqrtf(dx*dx + dy*dy);
            /* Use continuous angle with swirl distortion */
            float angle = atan2f(dy, dx) + dist * 0.02f + t;
            /* Use sin of angle*2 to avoid discontinuity at PI boundary */
            float v1 = sinf(angle * 4.0f) * 0.5f + 0.5f;
            float v2 = cosf(angle * 4.0f) * 0.5f + 0.5f;
            float v3 = sinf(dist * 0.05f - t * 2.0f) * 0.5f + 0.5f;
            Uint8 r = (Uint8)(v1 * 255);
            Uint8 g = (Uint8)(v2 * 255);
            Uint8 b = (Uint8)(v3 * 255);
            buf[y * w + x] = (0xFFU << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

void effect_burning_ship(Uint32 *buf, int w, int h, int time_ms) {
    /* Animated zoom into the Burning Ship fractal */
    float t = time_ms * 0.00008f;
    float zoom = 0.8f + sinf(t * 0.4f) * 0.6f;  /* Zoom oscillates */
    /* Center on the "ship" area */
    float cx = -1.755f + sinf(t * 0.2f) * 0.05f;
    float cy = -0.04f + cosf(t * 0.2f) * 0.02f;
    
    int max_iter = 80 + (int)(sinf(t) * 40 + 40);
    
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            /* Map pixel to complex plane (flipped Y for proper orientation) */
            float x0 = (px - w/2.0f) / (w/3.0f) / zoom + cx;
            float y0 = (py - h/2.0f) / (h/3.0f) / zoom + cy;
            
            float x = 0, y = 0;
            int iter = 0;
            
            /* Burning Ship: use absolute values */
            while (x*x + y*y <= 4.0f && iter < max_iter) {
                float xtemp = x*x - y*y + x0;
                y = fabsf(2*x*y) + y0;  /* Key difference: absolute value */
                x = xtemp;
                iter++;
            }
            
            if (iter == max_iter) {
                buf[py * w + px] = 0xFF000000;  /* Black for inside */
            } else {
                /* Smooth coloring */
                float smooth = iter + 1 - logf(logf(sqrtf(x*x + y*y))) / logf(2.0f);
                float hue = fmodf(smooth * 0.08f + t * 0.5f, 1.0f);
                
                /* Fire-like palette: black -> red -> orange -> yellow -> white */
                float r, g, b;
                if (hue < 0.25f) {
                    r = hue * 4.0f; g = 0; b = 0;
                } else if (hue < 0.5f) {
                    r = 1.0f; g = (hue - 0.25f) * 2.0f; b = 0;
                } else if (hue < 0.75f) {
                    r = 1.0f; g = 0.5f + (hue - 0.5f) * 2.0f; b = (hue - 0.5f) * 2.0f;
                } else {
                    r = 1.0f; g = 1.0f; b = 0.5f + (hue - 0.75f) * 2.0f;
                }
                buf[py * w + px] = (0xFFU << 24) | ((Uint8)(r*255) << 16) | ((Uint8)(g*255) << 8) | (Uint8)(b*255);
            }
        }
    }
}

void effect_mandelbrot(Uint32 *buf, int w, int h, int time_ms) {
    /* Animated zoom into the Mandelbrot set */
    MandelbrotCamera camera = mandelbrot_camera((Uint32)time_ms);
    double zoom = camera.zoom;  /* Zoom follows curated dive */
    double cx = camera.center_x; /* Pan toward a stable target */
    double cy = camera.center_y;
    
    int max_iter = camera.max_iter;  /* Higher iterations for detail */
    
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            /* Map pixel to complex plane */
            double x0 = cx + (px + 0.5 - w * 0.5) * 3.0 / (h * zoom);
            double y0 = cy + (py + 0.5 - h * 0.5) * 3.0 / (h * zoom);
            
            double x = 0, y = 0;
            int iter = 0;
            
            while (x*x + y*y <= 4.0 && iter < max_iter) {
                double xtemp = x*x - y*y + x0;
                y = 2*x*y + y0;
                x = xtemp;
                iter++;
            }
            
            /* Color based on iteration count with smooth coloring */
            if (iter == max_iter) {
                buf[py * w + px] = 0xFF040612;  /* Dark interior */
            } else {
                /* Smooth coloring using escape time */
                float smooth = iter + 1 - log2(log2(hypot(x, y)));
                float hue = fmodf(smooth * 0.025f + time_ms * 0.000045f, 1.0f);
                
                /* HSV to RGB (simplified) */
                float r, g, b;
                float h6 = hue * 6.0f;
                float f = h6 - floorf(h6);
                int hi = (int)h6 % 6;
                switch (hi) {
                    case 0: r = 1; g = f; b = 0; break;
                    case 1: r = 1-f; g = 1; b = 0; break;
                    case 2: r = 0; g = 1; b = f; break;
                    case 3: r = 0; g = 1-f; b = 1; break;
                    case 4: r = f; g = 0; b = 1; break;
                    default: r = 1; g = 0; b = 1-f; break;
                }
                buf[py * w + px] = (0xFFU << 24) | ((Uint8)(r*255) << 16) | ((Uint8)(g*255) << 8) | (Uint8)(b*255);
            }
        }
    }
}

/* Render modern effect directly to pixel buffer */
void render_modern_effect(Uint32 *buf, int w, int h) {
    Uint32 time_ms = SDL_GetTicks() - effect_time_base;
    switch (current_modern_effect) {
        case 0: effect_plasma(buf, w, h, time_ms); break;
        case 1: effect_tunnel(buf, w, h, time_ms); break;
        case 2: effect_rings(buf, w, h, time_ms); break;
        case 3: effect_swirl(buf, w, h, time_ms); break;
        case 4: effect_mandelbrot(buf, w, h, time_ms); break;
        case 5: effect_burning_ship(buf, w, h, time_ms); break;
    }
}

/* Global state */
int ROTATION_DELAY = 30000;
int logo_time = 4, image_time = 20;
int XMax = 0, YMax = 0;
UCHAR *buf_graf;
int GO = TRUE;
int SKIP = FALSE;
int NP = FALSE;
int LOCK = FALSE;
UCHAR MainPalArray [256 * 3];
UCHAR TargetPalArray [256 * 3];
int FadeCompleteFlag = 0;

// SDL2 globals
SDL_Window *window = NULL;
SDL_Renderer *renderer = NULL;
SDL_Texture *texture = NULL;

// Main loop state machine
typedef enum {
    STATE_LOGO_DISPLAY,
    STATE_LOGO_FADE,
    STATE_NEW_IMAGE,
    STATE_FADE_IN,
    STATE_ROTATE,
    STATE_FADE_OUT
} AppState;

AppState current_state = STATE_LOGO_DISPLAY;
int imageFuncList[NUM_IMAGE_FUNCTIONS];
int imageFuncListIndex = 0;
int paletteTypeNum = 0;
time_t ltime, mtime;
Uint32 *pixel_buffer = NULL;
int fade_dir = TRUE;
int logo_initialized = 0;

// Window defaults
int window_width = 640;
int window_height = 480;
int fullscreen = 0;
int userOptionImageFuncNum = -1;

#ifdef __EMSCRIPTEN__
EM_JS(int, is_mobile_device, (), {
    return (('ontouchstart' in window) || (navigator.maxTouchPoints > 0)) && (window.innerWidth <= 768);
});
EM_JS(int, get_canvas_width, (), {
    var isMobile = (('ontouchstart' in window) || (navigator.maxTouchPoints > 0)) && (window.innerWidth <= 768);
    return isMobile ? Math.min(window.innerWidth, screen.width) : 640;
});
EM_JS(int, get_canvas_height, (), {
    var isMobile = (('ontouchstart' in window) || (navigator.maxTouchPoints > 0)) && (window.innerWidth <= 768);
    if (isMobile) {
        // Leave room for touch controls on mobile (70px)
        return Math.min(window.innerHeight, screen.height) - 70;
    }
    return 480;
});
#endif

#ifdef __EMSCRIPTEN__
static Quality quality;

/* Size the drawing buffer: classic patterns keep their own resolution, modern
 * effects get as many pixels as the GPU can keep up with. */
static void size_canvas(int *w, int *h) {
    static double last_width, last_height, last_ratio;
    static int last_effect = -1;
    if (modern_mode) {
        double css_width, css_height, ratio = emscripten_get_device_pixel_ratio();
        emscripten_get_element_css_size("#canvas", &css_width, &css_height);
        if (css_width != last_width || css_height != last_height || ratio != last_ratio || current_modern_effect != last_effect) {
            quality_reset(&quality, css_width, css_height, ratio);
            last_width = css_width; last_height = css_height; last_ratio = ratio;
            last_effect = current_modern_effect;
        }
        *w = (int)fmax(css_width * quality.scale + 0.5, 1.0);
        *h = (int)fmax(css_height * quality.scale + 0.5, 1.0);
    } else {
        *w = XMax;
        *h = YMax;
    }
    int old_w, old_h;
    emscripten_get_canvas_element_size("#canvas", &old_w, &old_h);
    if (*w != old_w || *h != old_h) emscripten_set_canvas_element_size("#canvas", *w, *h);
}

static void set_world_uniforms(GLuint prog, double t) {
    World world = (World)(current_modern_effect - FIRST_WORLD);
    const Camera *cam = &flight.camera;
    double shape[4];
    world_shape(world, t, shape);
    glUniform3f(glGetUniformLocation(prog, "eye"), (float)cam->eye.x, (float)cam->eye.y, (float)cam->eye.z);
    glUniform3f(glGetUniformLocation(prog, "right"), (float)cam->right.x, (float)cam->right.y, (float)cam->right.z);
    glUniform3f(glGetUniformLocation(prog, "up"), (float)cam->up.x, (float)cam->up.y, (float)cam->up.z);
    glUniform3f(glGetUniformLocation(prog, "ahead"), (float)cam->ahead.x, (float)cam->ahead.y, (float)cam->ahead.z);
    glUniform4f(glGetUniformLocation(prog, "shape"), (float)shape[0], (float)shape[1], (float)shape[2], (float)shape[3]);
    glUniform1f(glGetUniformLocation(prog, "fade"), (float)world_fade);
}
#endif

// Render current frame to screen
void render_frame(void) {
#ifdef __EMSCRIPTEN__
    /* Check if we have GL context or fell back to SDL renderer */
    if (sdl_gl_ctx && gl_initialized) {
        int w, h;
        size_canvas(&w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        
        if (modern_mode) {
            /* Modern mode: GPU-rendered effects via shaders */
            float time_sec = (SDL_GetTicks() - effect_time_base) / 1000.0f;
            
            MandelbrotCamera camera;
            int perturb = 0;
            if (current_modern_effect == 4) {
                camera = mandelbrot_camera(SDL_GetTicks() - effect_time_base);
                if (use_mandelbrot_perturbation && mandelbrot_perturb_program)
                    perturb = upload_mandelbrot_reference(camera);
                if (mandelbrot_depth && !mandelbrot_perturb_program) {
                    mandelbrot_depth = 0;
                    restart_effect();
                    camera = mandelbrot_camera(0);
                    printf("Mandelbrot hybrid unavailable; returning to 200x\n");
                }
            }
            /* Compile on first use to keep page load fast */
            if (!perturb && !shader_programs[current_modern_effect])
                shader_programs[current_modern_effect] = create_program(fragment_shaders[current_modern_effect]);
            GLuint prog = perturb ? mandelbrot_perturb_program : shader_programs[current_modern_effect];
            glUseProgram(prog);
            
            glUniform1f(glGetUniformLocation(prog, "time"), time_sec);
            glUniform2f(glGetUniformLocation(prog, "resolution"), (float)w, (float)h);
            if (current_modern_effect == 4) {
                if (perturb) {
                    glActiveTexture(GL_TEXTURE1);
                    glBindTexture(GL_TEXTURE_2D, mandelbrot_orbit_texture);
                    glUniform1i(glGetUniformLocation(prog, "reference_orbit"), 1);
                    glActiveTexture(GL_TEXTURE0);
                } else {
                    glUniform2f(glGetUniformLocation(prog, "center"), (float)camera.center_x, (float)camera.center_y);
                }
                glUniform1f(glGetUniformLocation(prog, "zoom"), (float)camera.zoom);
                glUniform1i(glGetUniformLocation(prog, "max_iter"), camera.max_iter);
            }
            
            if (in_world()) set_world_uniforms(prog, time_sec);
            
            glBindBuffer(GL_ARRAY_BUFFER, gl_vbo);
            GLint posLoc = glGetAttribLocation(prog, "position");
            glEnableVertexAttribArray(posLoc);
            glVertexAttribPointer(posLoc, 2, GL_FLOAT, GL_FALSE, 0, 0);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisableVertexAttribArray(posLoc);
        } else {
            /* Classic mode: render pixel buffer as texture */
            convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
            
            glBindTexture(GL_TEXTURE_2D, classic_texture);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, XMax, YMax, GL_RGBA, GL_UNSIGNED_BYTE, pixel_buffer);
            
            glUseProgram(texture_program);
            glBindBuffer(GL_ARRAY_BUFFER, texture_vbo);
            GLint posLoc = glGetAttribLocation(texture_program, "position");
            glEnableVertexAttribArray(posLoc);
            glVertexAttribPointer(posLoc, 2, GL_FLOAT, GL_FALSE, 0, 0);
            
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, classic_texture);
            glUniform1i(glGetUniformLocation(texture_program, "tex"), 0);
            
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisableVertexAttribArray(posLoc);
        }
        
        SDL_GL_SwapWindow(window);
        return;
    }
    
    /* Fallback: SDL renderer path */
    if (renderer && texture) {
        if (modern_mode) {
            render_modern_effect(pixel_buffer, XMax, YMax);
        } else {
            convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
        }
        SDL_UpdateTexture(texture, NULL, pixel_buffer, XMax * sizeof(Uint32));
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, NULL, NULL);
        SDL_RenderPresent(renderer);
    }
#else
    if (modern_mode) {
        render_modern_effect(pixel_buffer, XMax, YMax);
    } else {
        convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
    }
    SDL_UpdateTexture(texture, NULL, pixel_buffer, XMax * sizeof(Uint32));
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, NULL, NULL);
    SDL_RenderPresent(renderer);
#endif
}

static void generate_current_image(void) {
    generate_image(
        (userOptionImageFuncNum < 0) ? imageFuncList[imageFuncListIndex] : userOptionImageFuncNum,
        buf_graf, XMax/2, YMax/2, XMax, YMax, 255);
}

/* Return from modern mode with a fresh pattern. The classic state machine does
 * not run in modern mode, so it may still be at the intro. */
static void resume_classic(void) {
    if (current_state == STATE_LOGO_DISPLAY || current_state == STATE_LOGO_FADE) {
        makeShuffledList(imageFuncList, NUM_IMAGE_FUNCTIONS);
        imageFuncListIndex = -1;  /* Will be incremented to 0 */
    }
    current_state = STATE_NEW_IMAGE;
    SKIP = FALSE;
}

/* Move to the previous (-1) or next (+1) effect or classic pattern */
static void step_effect(int step) {
    if (modern_mode) {
        int count = NUM_SOFTWARE_EFFECTS;
#ifdef __EMSCRIPTEN__
        if (gl_initialized) count = NUM_MODERN_EFFECTS;
#endif
        if (touring)
            current_modern_effect = FIRST_WORLD + (current_modern_effect - FIRST_WORLD + step + NUM_WORLDS) % NUM_WORLDS;
        else
            current_modern_effect = (current_modern_effect + step + count) % count;
        restart_effect();
        show_message(effect_names[current_modern_effect]);
    } else if (current_state == STATE_LOGO_DISPLAY || current_state == STATE_LOGO_FADE) {
        SKIP = TRUE;  /* No pattern list yet: just leave the intro */
        return;
    } else {
        imageFuncListIndex = (imageFuncListIndex + step + NUM_IMAGE_FUNCTIONS) % NUM_IMAGE_FUNCTIONS;
        generate_current_image();
        mtime = time(NULL) + image_time;  /* Give the new pattern its full time */
    }
    SKIP = FALSE;  /* Don't skip, we already changed */
    if (paused) render_frame();
}

/* The 3D worlds need WebGL. Returns 0 if they are unavailable. */
static int enter_world(void) {
#ifdef __EMSCRIPTEN__
    if (!gl_initialized) return 0;
    if (!in_world()) {
        modern_mode = 1;
        current_modern_effect = FIRST_WORLD + WORLD_MANDELBOX;
        restart_effect();
    }
    return 1;
#else
    return 0;
#endif
}

static void leave_flight_modes(void) {
    touring = arrows_fly = 0;
}

static void set_paused(int pause) {
    if (paused == pause) return;
    paused = pause;
    if (paused) pause_started = SDL_GetTicks();
    else effect_time_base += SDL_GetTicks() - pause_started;
}

#define TOUR_SECONDS 45.0
#define FADE_SECONDS 0.7
#define TOUR_IDLE_SECONDS 10.0      /* a tour waits this long after steering */
#define AUTOPILOT_IDLE_SECONDS 25.0 /* then the scripted camera returns */

/* Advance the current 3D world: steering, tour and fades */
static void update_world(double dt) {
    double t = (SDL_GetTicks() - effect_time_base) * 0.001;
    int steer = steering;
    double x = steer_x, y = steer_y;
    if (arrows_fly) {
        const Uint8 *keys = SDL_GetKeyboardState(NULL);
        double kx = keys[SDL_SCANCODE_RIGHT] - keys[SDL_SCANCODE_LEFT];
        double ky = keys[SDL_SCANCODE_UP] - keys[SDL_SCANCODE_DOWN];
        if (kx != 0.0 || ky != 0.0) { steer = 1; x = kx; y = ky; }
    }
    flight_update(&flight, (World)(current_modern_effect - FIRST_WORLD), t, dt, steer, x, y);
    world_seconds += dt;

    int hands_off = !flight.manual || flight.idle > TOUR_IDLE_SECONDS;
    int tour_due = touring && world_seconds > TOUR_SECONDS && hands_off;
    int autopilot_due = flight.manual && !arrows_fly && flight.idle > AUTOPILOT_IDLE_SECONDS;
    if (!fading_out && world_fade >= 1.0 && (tour_due || autopilot_due)) fading_out = 1;
    if (fading_out) {
        world_fade -= dt / FADE_SECONDS;
        if (steer) fading_out = 0;  /* taking the controls cancels the change */
        else if (world_fade <= 0.0) {
            world_fade = 0.0;
            fading_out = 0;
            if (tour_due) step_effect(1);
            else flight.manual = 0;
            flight_update(&flight, (World)(current_modern_effect - FIRST_WORLD), (SDL_GetTicks() - effect_time_base) * 0.001, 0.0, 0, 0.0, 0.0);
        }
    } else {
        world_fade = fmin(1.0, world_fade + dt / FADE_SECONDS);
    }
}

#ifdef __EMSCRIPTEN__
/* Called by the page while a finger or mouse steers; x and y are -1..1 */
EMSCRIPTEN_KEEPALIVE void acidwarp_steer(int active, double x, double y) {
    steering = active;
    steer_x = x;
    steer_y = y;
}
EMSCRIPTEN_KEEPALIVE int acidwarp_in_world(void) { return in_world() && !paused; }
#endif

// Handle SDL events
void handle_sdl_events(void) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
#ifdef __EMSCRIPTEN__
            emscripten_cancel_main_loop();
#endif
            restoreOldVideoMode();
            exit(0);
        } else if (event.type == SDL_KEYDOWN) {
            SDL_Keycode key = event.key.keysym.sym;
            /* Holding a key only repeats prev/next, never the toggles */
            if (event.key.repeat && key != SDLK_LEFT && key != SDLK_RIGHT) continue;
            if (key == SDLK_q || key == SDLK_ESCAPE) {
#ifdef __EMSCRIPTEN__
                emscripten_cancel_main_loop();
#endif
                restoreOldVideoMode();
                exit(0);
            } else if (key == SDLK_SPACE || key == SDLK_p) {
                set_paused(!paused);
            } else if (key == SDLK_l) {
                locked = !locked;
                LOCK = locked;
            } else if (key == SDLK_f) {
#ifndef __EMSCRIPTEN__  /* the page does this in the browser */
                /* Toggle fullscreen */
                Uint32 flags = SDL_GetWindowFlags(window);
                if (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) {
                    SDL_SetWindowFullscreen(window, 0);
                } else {
                    SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
                }
#endif
            } else if (key == SDLK_m) {
                /* Toggle modern/classic mode */
                leave_flight_modes();
                modern_mode = !modern_mode;
                if (modern_mode) restart_effect();
                else resume_classic();
                show_message(modern_mode ? effect_names[current_modern_effect] : "Classic");
            } else if (key == SDLK_t) {
                if (touring) {
                    touring = 0;
                    show_message("Tour off");
                } else if (enter_world()) {
                    touring = 1;
                    world_seconds = 0;
                    set_paused(0);
                    show_message("3D tour");
                }
            } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                if (arrows_fly) {
                    arrows_fly = 0;
                    show_message("Arrows change effect");
                } else if (enter_world()) {
                    arrows_fly = 1;
                    set_paused(0);
                    show_message("Arrows fly - Enter or OK to stop");
                }
            } else if (key == SDLK_d) {
                leave_flight_modes();
                modern_mode = 1;
                current_modern_effect = 4;
                restart_effect();
            } else if (key == SDLK_r) {
                use_mandelbrot_perturbation = !use_mandelbrot_perturbation;
                printf("Mandelbrot perturbation %s\n", use_mandelbrot_perturbation ? "on" : "off");
            } else if (key == SDLK_z) {
#ifdef __EMSCRIPTEN__
                if (mandelbrot_perturb_program) {
                    leave_flight_modes();
                    mandelbrot_depth = (mandelbrot_depth + 1) % (sizeof(mandelbrot_zoom_limits) / sizeof(mandelbrot_zoom_limits[0]));
                    modern_mode = 1;
                    current_modern_effect = 4;
                    use_mandelbrot_perturbation = 1;
                    restart_effect();
                    printf("Mandelbrot depth: %.0fx (dive restarted)\n", mandelbrot_zoom_limits[mandelbrot_depth]);
                } else {
                    printf("Mandelbrot deeper zoom requires the hybrid renderer\n");
                }
#endif
            } else if ((key == SDLK_LEFT || key == SDLK_RIGHT) && !arrows_fly) {
                step_effect(key == SDLK_RIGHT ? 1 : -1);
            }
        }
    }
}

void printStrArray(char *strArray[]) {
    char **strPtr;
    for (strPtr = strArray; **strPtr; ++strPtr)
        printf("%s", *strPtr);
}

void setNewVideoMode(void) {}

void newpal(void) {
    int pt = RANDOM(NUM_PALETTE_TYPES + 1);
    initPalArray(MainPalArray, pt);
}

int checkinput(void) { return 0; }

void processinput(void) {
    switch(checkinput()) {
        case 1: GO = !GO; break;
        case 2: SKIP = TRUE; break;
        case 3: exit(0); break;
        case 4: NP = TRUE; break;
        case 5: LOCK = !LOCK; break;
        case 6: ROTATION_DELAY = (ROTATION_DELAY > 5000) ? ROTATION_DELAY - 5000 : 0; break;
        case 7: ROTATION_DELAY += 5000; break;
    }
}

// Texture shader sources for classic mode (WebGL 1.0 / GLSL ES 1.0)
#ifdef __EMSCRIPTEN__
static const char *texture_vert_src = 
    "attribute vec2 position;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "    uv = position * 0.5 + 0.5;\n"
    "    uv.y = 1.0 - uv.y;\n"
    "    gl_Position = vec4(position, 0.0, 1.0);\n"
    "}\n";

static const char *texture_frag_src = 
    "precision highp float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D tex;\n"
    "void main() {\n"
    "    gl_FragColor = texture2D(tex, uv).bgra;\n"
    "}\n";
#endif

void graphicsinit(void) {
#ifdef __EMSCRIPTEN__
    // Get actual screen dimensions on web
    window_width = get_canvas_width();
    window_height = get_canvas_height();
    // Ensure minimum size
    if (window_width < 320) window_width = 320;
    if (window_height < 240) window_height = 240;
#endif
    XMax = window_width;
    YMax = window_height;
    buf_graf = (UCHAR *)malloc(XMax * YMax);
    pixel_buffer = (Uint32 *)malloc(XMax * YMax * sizeof(Uint32));

    SDL_Init(SDL_INIT_VIDEO);
    
#ifdef __EMSCRIPTEN__
    /* Try WebGL 2.0 first (OpenGL ES 3.0), fallback to WebGL 1.0 */
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    
    Uint32 win_flags = SDL_WINDOW_OPENGL;
    if (fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    window = SDL_CreateWindow("Acidwarp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, XMax, YMax, win_flags);
    
    if (!window) {
        printf("Failed to create window: %s\n", SDL_GetError());
        return;
    }
    
    sdl_gl_ctx = SDL_GL_CreateContext(window);
    if (!sdl_gl_ctx) {
        printf("Failed to create GL context: %s, falling back to SDL renderer\n", SDL_GetError());
        /* Fallback to SDL renderer */
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, XMax, YMax);
        return;
    }
    SDL_GL_MakeCurrent(window, sdl_gl_ctx);
    SDL_GL_SetSwapInterval(1);  // VSync
    
    const char *gl_version = (const char *)glGetString(GL_VERSION);
    const char *glsl_version = (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION);
    (void)gl_version;
    (void)glsl_version;
    
    /* Initialize modern effect shaders */
    init_gl_shaders();
    
    /* Create texture shader for classic mode */
    GLuint vs = compile_shader(GL_VERTEX_SHADER, texture_vert_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, texture_frag_src);
    texture_program = glCreateProgram();
    glAttachShader(texture_program, vs);
    glAttachShader(texture_program, fs);
    glLinkProgram(texture_program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    
    /* Create VBO for texture quad */
    float vertices[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glGenBuffers(1, &texture_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, texture_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    
    /* Create texture for classic mode pixel buffer */
    glGenTextures(1, &classic_texture);
    glBindTexture(GL_TEXTURE_2D, classic_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, XMax, YMax, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    
#else
    Uint32 win_flags = 0;
    if (fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    window = SDL_CreateWindow("Acidwarp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, XMax, YMax, win_flags);
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, XMax, YMax);
#endif
}

void restoreOldVideoMode(void) {
    if (texture) SDL_DestroyTexture(texture);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
}

/* ============================================================================
 * MAIN LOOP - State Machine (Emscripten compatible)
 * ============================================================================
 * Instead of nested for(;;) loops, we use a state machine that processes
 * one frame at a time. This allows the browser to remain responsive.
 */

void main_loop_iteration(void) {
    static Uint32 last_tick = 0;
    static int was_paused = 0;
    Uint32 tick = SDL_GetTicks();
    double frame_ms = tick - last_tick;
    last_tick = tick;
    handle_sdl_events();
    
    if (paused) {
#ifndef __EMSCRIPTEN__
        SDL_Delay(10);  /* in a browser this would busy-wait the page */
#endif
        was_paused = 1;
        return;
    }

    /* Modern effects animate from the clock; skip the classic pattern work */
    if (modern_mode) {
#ifdef __EMSCRIPTEN__
        /* Long gaps are a hidden tab, not a slow GPU */
        if (!was_paused && frame_ms < 1000.0) quality_frame(&quality, frame_ms);
#endif
        was_paused = 0;
        if (in_world()) update_world(fmin(frame_ms * 0.001, 0.25));
        render_frame();
        return;
    }

    /* Classic mode: throttle to match original speed (~30ms per frame) */
    Uint32 now = SDL_GetTicks();
    if (now - last_classic_frame_time < CLASSIC_FRAME_DELAY_MS) {
        return;  /* Skip this frame to slow down */
    }
    last_classic_frame_time = now;

    switch (current_state) {
        case STATE_LOGO_DISPLAY:
            if (!logo_initialized) {
                initPalArray(MainPalArray, RGBW_LIGHTNING_PAL);
                initPalArray(TargetPalArray, RGBW_LIGHTNING_PAL);
                writeBitmapImageToArray(buf_graf, NOAHS_FACE, XMax, YMax);
                ltime = time(NULL);
                mtime = ltime + logo_time;
                logo_initialized = 1;
            }
            
            if (logo_time == 0 || SKIP || time(NULL) > mtime) {
                current_state = STATE_LOGO_FADE;
                SKIP = FALSE;
                break;
            }
            
            processinput();
            if (GO) rollMainPalArrayAndLoadDACRegs(MainPalArray);
            render_frame();
            break;

        case STATE_LOGO_FADE:
            if (SKIP || FadeCompleteFlag) {
                FadeCompleteFlag = 0;
                SKIP = FALSE;
                makeShuffledList(imageFuncList, NUM_IMAGE_FUNCTIONS);
                imageFuncListIndex = -1;  // Will be incremented to 0
                current_state = STATE_NEW_IMAGE;
                break;
            }
            
            processinput();
            if (GO) rolNFadeBlkMainPalArrayNLoadDAC(MainPalArray);
            render_frame();
            break;

        case STATE_NEW_IMAGE:
            /* Move to next image */
            if (++imageFuncListIndex >= NUM_IMAGE_FUNCTIONS) {
                imageFuncListIndex = 0;
                makeShuffledList(imageFuncList, NUM_IMAGE_FUNCTIONS);
            }

            /* Generate new image */
            generate_current_image();

            /* Create new target palette */
            paletteTypeNum = RANDOM(NUM_PALETTE_TYPES + 1);
            initPalArray(TargetPalArray, paletteTypeNum);
            
            FadeCompleteFlag = 0;
            current_state = STATE_FADE_IN;
            render_frame();
            break;

        case STATE_FADE_IN:
            if (SKIP || FadeCompleteFlag) {
                FadeCompleteFlag = 0;
                SKIP = FALSE;
                ltime = time(NULL);
                mtime = ltime + image_time;
                current_state = STATE_ROTATE;
                break;
            }
            
            processinput();
            if (GO) rolNFadeMainPalAryToTargNLodDAC(MainPalArray, TargetPalArray);
            render_frame();
            break;

        case STATE_ROTATE:
            if (SKIP || (!LOCK && time(NULL) > mtime)) {
                SKIP = FALSE;
                FadeCompleteFlag = 0;
                current_state = STATE_FADE_OUT;
                break;
            }
            
            processinput();
            if (GO) rollMainPalArrayAndLoadDACRegs(MainPalArray);
            if (NP) { newpal(); NP = FALSE; }
            render_frame();
            break;

        case STATE_FADE_OUT:
            if (FadeCompleteFlag) {
                FadeCompleteFlag = 0;
                current_state = STATE_NEW_IMAGE;
                break;
            }
            
            processinput();
            if (GO) {
                if (fade_dir)
                    rolNFadeBlkMainPalArrayNLoadDAC(MainPalArray);
                else
                    rolNFadeWhtMainPalArrayNLoadDAC(MainPalArray);
            }
            render_frame();
            break;
    }
}

/* ============================================================================
 * MAIN
 * ============================================================================ */

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    RANDOMIZE();
    
    printf("Acidwarp WebGL Edition (2025)\n");
    printf("Hotkeys: [SPACE]=Pause [LEFT/RIGHT]=Prev/Next [L]=Lock [M]=Classic/Modern [D]=Mandelbrot Dive [T]=3D Tour [ENTER]=Fly [Z]=Zoom Step [F]=Fullscreen [ESC]=Quit\n");
    
    graphicsinit();

#ifdef __EMSCRIPTEN__
    /* The page scales the drawing buffer to this size */
    emscripten_set_element_css_size("#canvas", XMax, YMax);
    /* Let browser control the frame rate (typically 60fps via requestAnimationFrame) */
    emscripten_set_main_loop(main_loop_iteration, 0, 1);
#else
    /* Native: run our own loop */
    for (;;) {
        main_loop_iteration();
        SDL_Delay(16);  /* ~60fps */
    }
#endif

    restoreOldVideoMode();
    return 0;
}
