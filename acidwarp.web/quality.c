#include <math.h>
#include <string.h>
#include "quality.h"

#define START_PIXELS 300000.0
#define MIN_PIXELS   110000.0
#define MAX_PIXELS  8300000.0  /* 4K */
#define WINDOW_FRAMES 24
#define SETTLE_FRAMES 6
#define SMOOTH_MS 18.5  /* ~60 fps */
#define SLOW_MS   24.0  /* ~42 fps */
#define MAX_CAP_MS 45.0 /* slower than any real display: blame the GPU */

void quality_reset(Quality *quality, double css_width, double css_height, double pixel_ratio) {
    double area = fmax(css_width * css_height, 1.0);
    memset(quality, 0, sizeof(*quality));
    quality->max = fmin(fmax(pixel_ratio, 1.0), sqrt(MAX_PIXELS / area));
    quality->min = fmin(sqrt(MIN_PIXELS / area), quality->max);
    quality->scale = fmin(sqrt(START_PIXELS / area), quality->max);
    quality->ceiling = 1e9;
    quality->settling = SETTLE_FRAMES;
}

static int set_scale(Quality *quality, double scale) {
    scale = fmax(quality->min, fmin(quality->max, scale));
    if (fabs(scale - quality->scale) < 1e-9) return 0;
    quality->scale = scale;
    quality->settling = SETTLE_FRAMES;
    return 1;
}

int quality_frame(Quality *quality, double frame_ms) {
    if (quality->settling > 0) { quality->settling--; return 0; }
    quality->sum_ms += fmin(frame_ms, 1000.0);  /* e.g. a hidden tab */
    if (++quality->frames < WINDOW_FRAMES) return 0;
    double average = quality->sum_ms / quality->frames;
    quality->sum_ms = 0.0;
    quality->frames = 0;

    if (average > fmax(SLOW_MS, quality->cap_ms * 1.3)) {
        quality->good_windows = 0;
        /* Fewer pixels did not help twice in a row: the display is the limit */
        if (quality->before_ms > 0.0 && average > quality->before_ms * 0.93 && average < MAX_CAP_MS) {
            if (++quality->futile >= 2) {
                quality->cap_ms = average;
                quality->futile = 0;
                quality->before_ms = 0.0;
                quality->ceiling = 1e9;
                return set_scale(quality, quality->before_scale);
            }
        } else {
            quality->futile = 0;
            quality->before_scale = quality->scale;
        }
        if (quality->scale <= quality->min) return 0;
        quality->before_ms = average;
        quality->ceiling = quality->scale;
        return set_scale(quality, quality->scale * 0.75);
    }

    quality->futile = 0;
    quality->before_ms = 0.0;
    if (average > fmax(SMOOTH_MS, quality->cap_ms * 1.15)) return 0;
    /* Forget old limits slowly: a scene may have become cheaper */
    if (++quality->good_windows % 40 == 0) quality->ceiling *= 1.2;
    double next = fmin(quality->scale * 1.25, quality->max);
    return next < quality->ceiling * 0.97 ? set_scale(quality, next) : 0;
}
