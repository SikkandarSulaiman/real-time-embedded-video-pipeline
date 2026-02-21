#ifndef DARELAB_YUV422_H
#define DARELAB_YUV422_H

#include <stdint.h>

#define IMAGE_WIDTH  320U
#define IMAGE_HEIGHT 240U
#define IMAGE_YUV422_SIZE (IMAGE_WIDTH * IMAGE_HEIGHT * 2U)

extern const uint8_t g_ImageYUV422[IMAGE_YUV422_SIZE];


#define IMG1_SIZE 7396
extern const uint8_t g_Img1[IMG1_SIZE];

#define IMG2_SIZE 10262
extern const uint8_t g_Img2[IMG2_SIZE];


#endif /* DARELAB_YUV422_H */
