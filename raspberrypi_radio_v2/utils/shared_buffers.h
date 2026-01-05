#ifndef SHARED_BUFFERS_H
#define SHARED_BUFFERS_H

#include <stdint.h>

#define SHARED_BUF_16B_MSGFRAME      0U
#define SHARED_BUF_HDR       1U
#define SHARED_BUF_IMG0      2U
#define SHARED_BUF_IMG1      3U
#define SHARED_BUF_COUNT     4U

#define SHARED_CTRL_SIZE     16U
#define SHARED_HDR_SIZE      4U
#define SHARED_IMG_SIZE      (4U * 1024U)

uint8_t *shared_buf_get(uint8_t id);

#endif /* SHARED_BUFFERS_H */
