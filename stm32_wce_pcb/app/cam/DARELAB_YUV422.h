#ifndef DARELAB_YUV422_H
#define DARELAB_YUV422_H

#include <stdint.h>

#define IMAGE_WIDTH  320U
#define IMAGE_HEIGHT 240U
#define IMAGE_YUV422_SIZE (IMAGE_WIDTH * IMAGE_HEIGHT * 2U)

extern const uint8_t g_ImageYUV422[IMAGE_YUV422_SIZE];

#endif /* DARELAB_YUV422_H */
