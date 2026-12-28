#include <math.h>
#include "worlds.h"

static Vec3 vec(double x, double y, double z) { Vec3 v = {x, y, z}; return v; }
static Vec3 add(Vec3 a, Vec3 b, double k) { return vec(a.x + b.x * k, a.y + b.y * k, a.z + b.z * k); }
static double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static double length(Vec3 a) { return sqrt(dot(a, a)); }
static Vec3 scaled(Vec3 a, double k) { return vec(a.x * k, a.y * k, a.z * k); }
static Vec3 normalized(Vec3 a) { return scaled(a, 1.0 / fmax(length(a), 1e-12)); }
static Vec3 cross(Vec3 a, Vec3 b) {
    return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static double clamp(double x, double lo, double hi) { return fmax(lo, fmin(hi, x)); }
static double wrap(double x, double period) { return x - period * floor(x / period); }

static const struct {
    double speed;   /* top speed, units per second */
    double margin;  /* distance at which the flyer starts to slide along walls */
    double limit;   /* farthest distance from the origin; 0 = endless world */
    double period;  /* tiling period of an endless world */
} flight_rules[NUM_WORLDS] = {
    [WORLD_APOLLONIAN] = {0.35, 0.04, 0.0, 2.0},
    [WORLD_MANDELBULB] = {0.40, 0.08, 3.2, 0.0},
    [WORLD_MANDELBOX]  = {0.60, 0.08, 7.0, 0.0},
    [WORLD_MENGER]     = {0.60, 0.10, 0.0, 2.0},
    [WORLD_PUZZLE_BOX]    = {0.40, 0.06, 5.0, 0.0},
    [WORLD_QUATERNION] = {0.40, 0.08, 3.2, 0.0},
};

void world_shape(World world, double t, double shape[4]) {
    shape[0] = shape[1] = shape[2] = shape[3] = 0.0;
    switch (world) {
        case WORLD_APOLLONIAN: shape[0] = 1.12 + 0.10 * cos(t * 0.17); break;
        case WORLD_MANDELBULB: shape[0] = 6.5 + 2.5 * sin(t * 0.15); break;
        case WORLD_MANDELBOX:  shape[0] = 2.95 + 0.05 * sin(t * 0.07); break;
        case WORLD_PUZZLE_BOX:
            shape[0] = 0.24 + 0.22 * sin(t * 0.11);
            shape[1] = 0.07 + 0.45 * sin(t * 0.083 + 1.0);
            break;
        case WORLD_QUATERNION:
            shape[0] = 0.45 * cos(0.5 + t * 0.15) - 0.3;
            shape[1] = 0.45 * cos(3.9 + t * 0.21);
            shape[2] = 0.45 * cos(1.4 + t * 0.16);
            shape[3] = 0.45 * cos(1.1 + t * 0.29);
            break;
        default: break;
    }
}

static double apollonian_distance(Vec3 p, double s) {
    double scale = 1.0;
    for (int i = 0; i < 7; i++) {
        p = vec(-1.0 + wrap(p.x + 1.0, 2.0), -1.0 + wrap(p.y + 1.0, 2.0), -1.0 + wrap(p.z + 1.0, 2.0));
        double k = s / dot(p, p);
        p = scaled(p, k);
        scale *= k;
    }
    return 0.25 * fabs(p.y) / scale;
}

static double mandelbulb_distance(Vec3 p, double power) {
    Vec3 z = p;
    double dr = 1.0, r = length(z);
    for (int i = 0; i < 6 && r <= 2.0; i++) {
        double theta = acos(clamp(z.y / fmax(r, 1e-6), -1.0, 1.0)) * power;
        double phi = atan2(z.z, z.x) * power;
        dr = pow(r, power - 1.0) * power * dr + 1.0;
        z = add(p, vec(sin(theta) * cos(phi), cos(theta), sin(theta) * sin(phi)), pow(r, power));
        r = length(z);
    }
    return 0.5 * log(fmax(r, 1e-6)) * r / dr;
}

static double mandelbox_distance(Vec3 p, double s) {
    Vec3 z = p;
    double dr = 1.0;
    for (int i = 0; i < 10; i++) {
        z = vec(clamp(z.x, -1, 1) * 2 - z.x, clamp(z.y, -1, 1) * 2 - z.y, clamp(z.z, -1, 1) * 2 - z.z);
        double k = clamp(1.0 / dot(z, z), 1.0, 4.0);
        z = add(p, z, k * s);
        dr = dr * k * fabs(s) + 1.0;
    }
    return (length(z) - 2.0) / dr;
}

static double menger_distance(Vec3 p) {
    double d = -1e9, scale = 1.0;
    for (int i = 0; i < 5; i++) {
        double x = fabs(1.0 - 3.0 * fabs(wrap(p.x * scale, 2.0) - 1.0));
        double y = fabs(1.0 - 3.0 * fabs(wrap(p.y * scale, 2.0) - 1.0));
        double z = fabs(1.0 - 3.0 * fabs(wrap(p.z * scale, 2.0) - 1.0));
        scale *= 3.0;
        d = fmax(d, (fmin(fmax(x, y), fmin(fmax(y, z), fmax(z, x))) - 1.0) / scale);
    }
    return d;
}

static double puzzle_box_distance(Vec3 p, double a, double b) {
    double ca = cos(a), sa = sin(a), cb = cos(b), sb = sin(b), scale = 1.0, swap;
    for (int i = 0; i < 6; i++) {
        p = vec(fabs(p.x), fabs(p.y), fabs(p.z));
        if (p.x < p.y) { swap = p.x; p.x = p.y; p.y = swap; }
        if (p.x < p.z) { swap = p.x; p.x = p.z; p.z = swap; }
        if (p.y < p.z) { swap = p.y; p.y = p.z; p.z = swap; }
        p = vec(ca * p.x - sa * p.y, sa * p.x + ca * p.y, p.z);
        p = vec(p.x, cb * p.y - sb * p.z, sb * p.y + cb * p.z);
        p.z = 1.0 / 3.0 - fabs(p.z - 1.0 / 3.0);
        p = vec(p.x * 3.0 - 2.0, p.y * 3.0 - 2.0, p.z * 3.0);
        scale *= 3.0;
    }
    Vec3 q = vec(fabs(p.x) - 1.0, fabs(p.y) - 1.0, fabs(p.z) - 1.0);
    double outside = length(vec(fmax(q.x, 0.0), fmax(q.y, 0.0), fmax(q.z, 0.0)));
    return (outside + fmin(fmax(q.x, fmax(q.y, q.z)), 0.0)) / scale;
}

static double quaternion_distance(Vec3 p, const double c[4]) {
    double z[4] = {p.x, p.y, p.z, 0.0}, m = dot(p, p), dz = 1.0;
    for (int i = 0; i < 11 && m <= 256.0; i++) {
        dz *= 4.0 * m;
        double x = z[0];
        z[0] = x * x - z[1] * z[1] - z[2] * z[2] - z[3] * z[3] + c[0];
        for (int j = 1; j < 4; j++) z[j] = 2.0 * x * z[j] + c[j];
        m = z[0] * z[0] + z[1] * z[1] + z[2] * z[2] + z[3] * z[3];
    }
    return m > 1.0 ? 0.25 * log(m) * sqrt(m / dz) : 0.0;
}

double world_distance(World world, Vec3 p, const double shape[4]) {
    switch (world) {
        case WORLD_APOLLONIAN: return apollonian_distance(p, shape[0]);
        case WORLD_MANDELBULB: return mandelbulb_distance(p, shape[0]);
        case WORLD_MANDELBOX:  return mandelbox_distance(p, shape[0]);
        case WORLD_MENGER:     return menger_distance(p);
        case WORLD_PUZZLE_BOX:    return puzzle_box_distance(p, shape[0], shape[1]);
        case WORLD_QUATERNION: return quaternion_distance(p, shape);
        default: return 1.0;
    }
}

static void look(Camera *camera, Vec3 ahead, double roll) {
    camera->ahead = normalized(ahead);
    camera->right = normalized(cross(camera->ahead, vec(roll, 1.0, 0.0)));
    camera->up = cross(camera->right, camera->ahead);
}

static void orbit(Camera *camera, double radius, double yaw, double pitch) {
    camera->eye = vec(radius * cos(yaw) * cos(pitch), radius * sin(pitch), radius * sin(yaw) * cos(pitch));
    look(camera, scaled(camera->eye, -1.0), 0.0);
}

/* Distance along z minus distance along x gives a staircase through the Menger
 * tunnels: legs of 4 units, alternating between the two axes. */
static double stairs(double u) {
    double leg = wrap(u, 8.0);
    return 4.0 * floor(u / 8.0) + fmin(leg, 4.0);
}

/* The staircase averaged over u +/- w, which rounds off its corners */
static Vec3 smooth_stairs(double u, double w) {
    double x = 0.0, z = 0.0;
    for (int i = 0; i < 16; i++) {
        double v = u + w * ((i + 0.5) / 8.0 - 1.0);
        z += stairs(v) / 16.0;
        x += stairs(v - 4.0) / 16.0;
    }
    return vec(x, 0.0, z);
}

void world_autopilot(World world, double t, Camera *camera) {
    double a;
    switch (world) {
        case WORLD_APOLLONIAN:
            /* The avenues between the pillars, at x or z = 1 */
            a = wrap(1.0 + t * 0.22, 8.0);
            camera->eye = add(vec(1.0, 0.45 + 0.12 * sin(t * 0.13), 1.0), smooth_stairs(a, 0.7), 1.0);
            {
                Vec3 ahead = normalized(add(smooth_stairs(a + 1.0, 1.0), smooth_stairs(a - 0.2, 1.0), -1.0));
                double sway = 0.45 * sin(t * 0.15);
                look(camera, add(ahead, vec(sway, 0.22 * sin(t * 0.11), -sway), 1.0), 0.2 * sin(t * 0.12));
            }
            break;
        case WORLD_MANDELBULB:
            orbit(camera, 2.35 + 0.35 * sin(t * 0.19), t * 0.2, 0.5 * sin(t * 0.13));
            break;
        case WORLD_MANDELBOX: {
            /* Back and forth along the open corridor at x = y = 1, starting each
             * turn early so the view stays on the city */
            a = 0.6 + t * 0.07;
            double yaw = a + 2.0708 + 0.45 * sin(2.0 * a + 1.0) + 0.25 * sin(t * 0.21);
            double pitch = 0.25 * sin(t * 0.16);
            camera->eye = vec(1.0 + 0.07 * sin(t * 0.23), 1.0 + 0.07 * cos(t * 0.19), 3.1 * cos(a));
            look(camera, vec(sin(yaw) * cos(pitch), sin(pitch), cos(yaw) * cos(pitch)), 0.25 * sin(t * 0.09));
            break;
        }
        case WORLD_MENGER: {
            double u = wrap(1.0 + t * 0.45, 8.0);
            camera->eye = smooth_stairs(u, 0.5);
            Vec3 ahead = add(smooth_stairs(u + 0.9, 0.9), smooth_stairs(u - 0.1, 0.9), -1.0);
            ahead = add(normalized(ahead), vec(0.25 * sin(t * 0.17), 0.3 * sin(t * 0.13), -0.25 * sin(t * 0.17)), 1.0);
            look(camera, ahead, 0.3 * sin(t * 0.11));
            break;
        }
        case WORLD_PUZZLE_BOX:
            orbit(camera, 3.7 + 0.8 * sin(t * 0.13), t * 0.15, 0.6 * sin(t * 0.11));
            break;
        default:
            orbit(camera, 2.4 + 0.5 * sin(t * 0.12), t * 0.17, 0.5 * sin(t * 0.14));
            break;
    }
}

static Vec3 wall_normal(World world, Vec3 p, const double shape[4]) {
    const double e = 1e-4;
    return normalized(vec(
        world_distance(world, add(p, vec(1, 0, 0), e), shape) - world_distance(world, add(p, vec(1, 0, 0), -e), shape),
        world_distance(world, add(p, vec(0, 1, 0), e), shape) - world_distance(world, add(p, vec(0, 1, 0), -e), shape),
        world_distance(world, add(p, vec(0, 0, 1), e), shape) - world_distance(world, add(p, vec(0, 0, 1), -e), shape)));
}

static void rotate(Vec3 *a, Vec3 *b, double angle) {
    Vec3 a0 = *a;
    *a = add(scaled(a0, cos(angle)), *b, sin(angle));
    *b = add(scaled(*b, cos(angle)), a0, -sin(angle));
}

void flight_update(Flight *flight, World world, double t, double dt, int steering, double steer_x, double steer_y) {
    Camera *cam = &flight->camera;
    double shape[4];

    if (steering && !flight->manual) {
        world_autopilot(world, t, cam);
        flight->manual = 1;
        flight->turn_x = flight->turn_y = 0.0;
    }
    if (!flight->manual) {
        world_autopilot(world, t, cam);
        return;
    }
    flight->idle = steering ? 0.0 : flight->idle + dt;

    /* Turn: ease towards the requested rate, then rotate the camera itself */
    double ease = 1.0 - exp(-dt * 6.0);
    flight->turn_x += ((steering ? clamp(steer_x, -1, 1) : 0.0) - flight->turn_x) * ease;
    flight->turn_y += ((steering ? clamp(steer_y, -1, 1) : 0.0) - flight->turn_y) * ease;
    rotate(&cam->ahead, &cam->right, flight->turn_x * 1.3 * dt);
    rotate(&cam->ahead, &cam->up, flight->turn_y * 1.3 * dt);
    cam->ahead = normalized(cam->ahead);
    cam->right = normalized(cross(cam->ahead, cam->up));
    cam->up = cross(cam->right, cam->ahead);

    /* Move: slow down near walls, and drop the part of the motion that heads
     * into them. Small steps, each no longer than the free distance. */
    double speed = flight_rules[world].speed, margin = flight_rules[world].margin;
    world_shape(world, t, shape);
    for (int i = 0; i < 4; i++) {
        double d = world_distance(world, cam->eye, shape);
        double step = fmin(speed * clamp(d / (2.0 * margin), 0.2, 1.0) * dt / 4.0, fmax(d, 0.0) * 0.5);
        Vec3 move = cam->ahead;
        if (d < margin) {
            Vec3 normal = wall_normal(world, cam->eye, shape);
            double into = dot(move, normal), closeness = 1.0 - clamp(d / margin, 0.0, 1.0);
            if (into < 0.0) move = add(move, normal, -into * fmin(1.0, 2.0 * closeness));
            /* Walls move as a world changes shape: get pushed along by them */
            cam->eye = add(cam->eye, normal, fmax(0.0, margin * 0.5 - d) * fmin(1.0, dt * 15.0));
        }
        cam->eye = add(cam->eye, move, step);
    }

    double limit = flight_rules[world].limit, period = flight_rules[world].period;
    if (limit > 0.0 && length(cam->eye) > limit) cam->eye = scaled(normalized(cam->eye), limit);
    if (period > 0.0) cam->eye = vec(wrap(cam->eye.x, period), wrap(cam->eye.y, period), wrap(cam->eye.z, period));
}
