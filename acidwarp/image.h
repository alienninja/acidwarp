#ifndef IMAGE_H
#define IMAGE_H

#include <stdint.h>
#include "handy.h"

#define NUM_IMAGE_FUNCTIONS 41  /* generate_image() cases 0-40 */

void makeShuffledList(int *list, int listSize);
int generate_image(int imageFuncNum, UCHAR *buf_graf, int xcenter, int ycenter, int xmax, int ymax, int colormax);
void convert_8bit_to_32bit(const UCHAR *src, uint32_t *dst, int width, int height, const UCHAR *palette);

#endif
