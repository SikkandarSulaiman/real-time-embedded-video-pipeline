#include "shared_buffers.h"
#include "message.h"
#include <stddef.h>

#define SHARED_CTRL_BUF_SIZE    sizeof(MSG_T)

/* Shared buffers - centralized memory management */
static __attribute__((section(".raw_buffers"), aligned(32))) uint8_t g_ctrl_buf_rx[SHARED_CTRL_BUF_SIZE];
static __attribute__((section(".raw_buffers"), aligned(32))) uint8_t g_ctrl_buf_tx[SHARED_CTRL_BUF_SIZE];
static __attribute__((section(".raw_buffers"), aligned(32))) uint8_t g_jpeg_buf[JPEG_BUFFER_COUNT][JPEG_BUFFER_SIZE];
static __attribute__((section(".raw_buffers"), aligned(32))) uint8_t g_frame_buf[FRAME_BUFFER_COUNT][FRAME_BUFFER_SIZE];

uint8_t *shared_buf_get(uint8_t id) {
    switch (id) {
        case SHARED_BUF_CTRL_RX:
            return g_ctrl_buf_rx;
        case SHARED_BUF_CTRL_TX:
            return g_ctrl_buf_tx;
        case SHARED_BUF_FRAME0:
            return g_frame_buf[0];
        case SHARED_BUF_FRAME1:
            return g_frame_buf[1];
        case SHARED_BUF_JPEG0:
            return g_jpeg_buf[0];
        case SHARED_BUF_JPEG1:
            return g_jpeg_buf[1];
        default:
            return NULL;
    }
}

uint32_t shared_buf_get_size(uint8_t id) {
    switch (id) {
        case SHARED_BUF_CTRL_RX:
        case SHARED_BUF_CTRL_TX:
            return SHARED_CTRL_BUF_SIZE;
        case SHARED_BUF_JPEG0:
        case SHARED_BUF_JPEG1:
            return JPEG_BUFFER_SIZE;
        case SHARED_BUF_FRAME0:
        case SHARED_BUF_FRAME1:
            return FRAME_BUFFER_SIZE;
        default:
            return 0;
    }
}
