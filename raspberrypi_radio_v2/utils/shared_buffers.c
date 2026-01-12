#include "shared_buffers.h"

static uint8_t g_ctrl_buf_rx[SHARED_CTRL_SIZE];
static uint8_t g_ctrl_buf_tx[SHARED_CTRL_SIZE];
static uint8_t g_hdr_buf[SHARED_HDR_SIZE];
static uint8_t g_img_buf[2][SHARED_IMG_SIZE];

uint8_t *shared_buf_get(uint8_t id) {
    switch (id) {
        case SHARED_BUF_CTRL_RX:
            return g_ctrl_buf_rx;
        case SHARED_BUF_CTRL_TX:
            return g_ctrl_buf_tx;
        case SHARED_BUF_HDR:
            return g_hdr_buf;
        case SHARED_BUF_IMG0:
            return g_img_buf[0];
        case SHARED_BUF_IMG1:
            return g_img_buf[1];
        default:
            return 0;
    }
}
