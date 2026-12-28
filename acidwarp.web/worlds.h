#ifndef WORLDS_H
#define WORLDS_H

/* The 3D fractal worlds: their geometry, scripted cameras and manual flight.
 * The distance functions here mirror map() in each world's fragment shader so
 * that the flyer can slide along walls; change them together. */

typedef enum {
    WORLD_APOLLONIAN,
    WORLD_MANDELBULB,
    WORLD_MANDELBOX,
    WORLD_MENGER,
    WORLD_PUZZLE_BOX,
    WORLD_QUATERNION,
    NUM_WORLDS
} World;

typedef struct { double x, y, z; } Vec3;

typedef struct { Vec3 eye, right, up, ahead; } Camera;

typedef struct {
    Camera camera;
    double turn_x, turn_y;  /* smoothed steering */
    double idle;            /* seconds since the last steering input */
    int manual;             /* 0 = scripted camera */
} Flight;

void world_shape(World world, double t, double shape[4]);
double world_distance(World world, Vec3 p, const double shape[4]);
void world_autopilot(World world, double t, Camera *camera);

/* Advance by dt seconds. steer_x/steer_y are -1..1 (right/up positive). The
 * first steering input takes over from the scripted camera. */
void flight_update(Flight *flight, World world, double t, double dt, int steering, double steer_x, double steer_y);

#endif
