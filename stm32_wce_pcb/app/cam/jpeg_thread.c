#include "master_thread.h"
#include "serial_log.h"
#include "jpeg_encoder.h"
#include "jpeg.h"
#include "message.h"

extern JPEG_HandleTypeDef hjpeg;

static inline void dcache_clean_invalidate_range(const void *addr, uint32_t size)
{
    const uint32_t cache_line = 32U;
    uint32_t start = ((uint32_t)addr) & ~(cache_line - 1U);
    uint32_t end = ((uint32_t)addr + size + cache_line - 1U) & ~(cache_line - 1U);

    if (size > 0U) {
        SCB_CleanInvalidateDCache_by_Addr((uint32_t *)start, end - start);
    }
}

void JpegThread(void *argument)
{
    uint32_t start_time = 0;;
    uprintf("%s:%d, JPEG Thread Started\r\n", __FILE__, __LINE__);

    while (1) {
        MSG_T msg;
        uint32_t jpeg_size_local = 0;

        /* Wait for command from master */
        if (osMessageQueueGet(jpeg_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }
        start_time = HAL_GetTick();

        uint8_t *src_buf = (uint8_t *)msg.val_u32;
        uint8_t *dst_buf = (uint8_t *)msg.aux_payload;

        if (src_buf != NULL && dst_buf != NULL) {
            if (JPEG_EncodeImage(&hjpeg, src_buf, dst_buf, JPEG_BUFFER_SIZE, &jpeg_size_local) == HAL_OK) {
                /* Flush JPEG output to RAM for subsequent DMA reads */
                dcache_clean_invalidate_range(dst_buf, jpeg_size_local);
                /* STRONG barriers: Ensure MDMA writes flushed from write buffers and visible across bus matrix */
                __DSB();  // Data Synchronization Barrier - flush write buffers
                __DMB();  // Data Memory Barrier - ensure memory transactions ordered
                __ISB();  // Instruction Synchronization Barrier - flush pipeline
                msg.aux_payload = jpeg_size_local;
            } else {
                uprintf("%s:%d, JPEG: Failed\r\n", __FILE__, __LINE__);
                msg.aux_payload = 0;
            }
        } else {
            msg.aux_payload = 0;
        }


        uint8_t frame_eoi = 0;
        while (frame_eoi == 0) {
            for (uint16_t i = jpeg_size_local - 32; i < jpeg_size_local - 1; i++) {
                if (dst_buf[i] == 0xFF && dst_buf[i + 1] == 0xD9) {
                    frame_eoi = 1;
                    break;
                }
            }
            osDelay(1);
        }

        for (uint16_t i = jpeg_size_local - 16; i < jpeg_size_local; i++) {
            uprintf("%02X ", dst_buf[i]);
        }
        uprintf("\r\n");

        uprintf("   [JPEG] %lums\r\n", HAL_GetTick() - start_time);
        /* Signal completion to master */
        osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
    }
}
