#ifndef QUALITY_H
#define QUALITY_H

/* Picks how many pixels to draw: starts low, sharpens while the frame rate
 * holds and backs off when it does not. */
typedef struct {
    double scale;           /* drawing buffer pixels per CSS pixel */
    double min, max;
    double ceiling;         /* scale that recently proved too slow */
    double cap_ms;          /* frame time of a display that is itself slow, or 0 */
    double sum_ms;
    int frames, settling, good_windows, futile;
    double before_ms, before_scale;
} Quality;

void quality_reset(Quality *quality, double css_width, double css_height, double pixel_ratio);
int quality_frame(Quality *quality, double frame_ms);  /* returns 1 if scale changed */

#endif
