/**
 * Shared Buffers Implementation for nRF/Zephyr
 * Centralized memory management for image data pipeline
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "shared_buffers.h"
#include <string.h>

LOG_MODULE_REGISTER(shared_buffers, LOG_LEVEL_DBG);

/* Static buffer allocations - aligned for DMA */
static uint8_t __aligned(64) buf_img0[SHARED_IMG_SIZE];
static uint8_t __aligned(64) buf_img1[SHARED_IMG_SIZE];

/* Buffer lookup table */
static struct {
    uint8_t *ptr;
    uint32_t size;
} buffer_table[SHARED_BUF_COUNT] = {
    [SHARED_BUF_IMG0]    = { .ptr = buf_img0,    .size = SHARED_IMG_SIZE },
    [SHARED_BUF_IMG1]    = { .ptr = buf_img1,    .size = SHARED_IMG_SIZE },
};

void shared_buffers_init(void)
{
    /* Clear all buffers */
    memset(buf_img0, 0, SHARED_IMG_SIZE);
    memset(buf_img1, 0, SHARED_IMG_SIZE);
    
    LOG_INF("Shared buffers initialized:");
    LOG_INF("  IMG0:    %u bytes @ %p", SHARED_IMG_SIZE, (void*)buf_img0);
    LOG_INF("  IMG1:    %u bytes @ %p", SHARED_IMG_SIZE, (void*)buf_img1);
}

uint8_t *shared_buf_get(uint8_t id)
{
    if (id >= SHARED_BUF_COUNT) {
        LOG_ERR("Invalid buffer ID: %u", id);
        return NULL;
    }
    return buffer_table[id].ptr;
}

uint32_t shared_buf_get_size(uint8_t id)
{
    if (id >= SHARED_BUF_COUNT) {
        LOG_ERR("Invalid buffer ID: %u", id);
        return 0;
    }
    return buffer_table[id].size;
}
