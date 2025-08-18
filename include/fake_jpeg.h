#ifndef FAKE_JPEG_H
#define FAKE_JPEG_H

#include <zephyr/kernel.h>
#include <stdint.h>

int generate_fake_jpeg(uint8_t **out_buf, int *out_len, int target_kb);

#endif
