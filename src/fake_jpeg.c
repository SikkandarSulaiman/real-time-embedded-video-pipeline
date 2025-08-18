#include "fake_jpeg.h"
#include <string.h>

int generate_fake_jpeg(uint8_t **out_buf, int *out_len, int target_kb)
{
    int target = target_kb * 1024;
    if (target < 4) return -1;

    uint8_t *buf = k_malloc(target);
    if (!buf) return -ENOMEM;

    // JPEG SOI marker
    buf[0] = 0xFF;
    buf[1] = 0xD8;

    // 填充随机内容
    for (int i = 2; i < target - 2; i++) {
        buf[i] = (uint8_t)(i * 37 + 13); // 简单伪随机
    }

    // JPEG EOI marker
    buf[target - 2] = 0xFF;
    buf[target - 1] = 0xD9;

    *out_buf = buf;
    *out_len = target;
    return 0;
}
