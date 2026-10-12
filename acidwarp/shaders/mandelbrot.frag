#version 330 core
// DOUBLE PRECISION Mandelbrot for deep zoom
#extension GL_ARB_gpu_shader_fp64 : enable
out vec4 FragColor;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_zoom;
uniform float u_swirl;
uniform vec2 u_center_hi;
uniform vec2 u_center_lo;
uniform int u_max_iter;

// Three-Color Gradient Palette
vec3 palette3(float t, vec3 a, vec3 b, vec3 c) {
    // t in [0,1]; a, b, c are colors
    if (t < 0.5) {
        float f = t * 2.0;
        return mix(a, b, f);
    } else {
        float f = (t - 0.5) * 2.0;
        return mix(b, c, f);
    }
}

void main() {
    // Convert uniforms to double
    dvec2 center = dvec2(u_center_hi) + dvec2(u_center_lo);
    dvec2 uv = (dvec2(gl_FragCoord.xy) / dvec2(u_resolution)) * 2.0 - 1.0;
    uv.x *= double(u_resolution.x) / double(u_resolution.y);
    double scale = 1.5 / double(u_zoom);
    // Swirl
    double cs = double(cos(u_swirl));
    double sn = double(sin(u_swirl));
    dvec2 offset = dvec2(cs * uv.x - sn * uv.y, sn * uv.x + cs * uv.y) * scale;
    dvec2 c = center + offset;
    dvec2 z0 = dvec2(0.0);
    int iter = 0;
    for (; iter < u_max_iter; ++iter) {
        double x = (z0.x * z0.x - z0.y * z0.y) + c.x;
        double y = (2.0 * z0.x * z0.y) + c.y;
        z0 = dvec2(x, y);
        if (dot(z0, z0) > 4.0) break;
    }
    if (iter == u_max_iter) {
        FragColor = vec4(0.015, 0.025, 0.07, 1.0);
        return;
    }
    float mu = float(iter) + 1.0 - log2(log2(float(length(z0))));
    // Three-Color Gradient
    vec3 color_a = vec3(0.1, 0.2, 0.8); // blue
    vec3 color_b = vec3(0.9, 0.8, 0.2); // yellow
    vec3 color_c = vec3(0.8, 0.1, 0.2); // red
    float color_cycle = mod(u_time * 0.045, 1.0);
    float t = mod(mu * 0.025 + color_cycle, 1.0);
    FragColor = vec4(palette3(t, color_a, color_b, color_c), 1.0);
}
