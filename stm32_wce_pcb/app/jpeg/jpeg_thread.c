#include "image_flow_coordinator.h"
#include "serial_log.h"
#include "jpeg_encoder.h"
#include "jpeg.h"
#include "message.h"
#include "cache_utils.h"
#include "shared_buffers.h"
#include "message_router.h"

osMessageQueueId_t jpeg_msg_queue = NULL;

void JpegThread(void *argument)
{
    uint32_t start_time = 0;
    uint32_t jpeg_size_local = 0;
    uint8_t *src_buf = NULL;
    uint8_t *dst_buf = NULL;
    uint8_t jpeg_eoi_detected = 0;
    uint8_t jpeg_eoi_timeout_ms = 0;
    uprintf("%s:%d, JPEG Thread Started\r\n", __FILE__, __LINE__);

    while (1) {
        MSG_T msg;
        jpeg_size_local = 0;
        jpeg_eoi_detected = 0;
        jpeg_eoi_timeout_ms = 10;

        /* Wait for command from master */
        if (osMessageQueueGet(jpeg_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }
        
        /* Filter: Only process messages destined for this task */
        if (msg.dest_task != TASK_JPEG_CONVERT) {
            continue;
        }
        start_time = HAL_GetTick();

        uint8_t in_idx = msg.shared_bufs.in;
        uint8_t out_idx = msg.shared_bufs.out;
        
        if (((in_idx - SHARED_BUF_FRAME0)  >= FRAME_BUFFER_COUNT) || ((out_idx - SHARED_BUF_JPEG0) >= JPEG_BUFFER_COUNT)) {
            uprintf("%s:%d, JPEG: Invalid buffer indices in=%u out=%u\r\n", __FILE__, __LINE__, in_idx, out_idx);
            msg.ack = -1;
            route_message(&msg);
            continue;
        }

        src_buf = shared_buf_get(in_idx);
        dst_buf = shared_buf_get(out_idx);

        if (NULL == src_buf || NULL == dst_buf) {
            uprintf("%s:%d, JPEG: Invalid input/output buffer %p, %p\r\n", __FILE__, __LINE__, src_buf, dst_buf);
            msg.ack = -1; /* indicate failure */
            route_message(&msg);
            continue;
        }

        /* Ensure MDMA sees the latest YUV data when cache is enabled */
        cache_dcache_clean_range(src_buf, FRAME_BUFFER_SIZE);

        if (JPEG_EncodeImage(&hjpeg, src_buf, dst_buf, JPEG_BUFFER_SIZE, &jpeg_size_local) == HAL_OK) {
            /* Flush JPEG output to RAM for subsequent DMA reads */
            cache_dcache_clean_invalidate_range(dst_buf, jpeg_size_local);
            /* STRONG barriers: Ensure MDMA writes flushed from write buffers and visible across bus matrix */
            __DSB();  // Data Synchronization Barrier - flush write buffers
            __DMB();  // Data Memory Barrier - ensure memory transactions ordered
            __ISB();  // Instruction Synchronization Barrier - flush pipeline
        } else {
            uprintf("%s:%d, JPEG: Failed\r\n", __FILE__, __LINE__);
            msg.ack = -1; /* indicate failure */
            route_message(&msg);
            continue;
        }

        while ((jpeg_eoi_detected == 0) && (jpeg_eoi_timeout_ms > 0)) {
            uint32_t start = (jpeg_size_local > 32U) ? (jpeg_size_local - 32U) : 0U;
            for (uint32_t i = start; i + 1U < jpeg_size_local; i++) {
                if (dst_buf[i] == 0xFF && dst_buf[i + 1] == 0xD9) {
                    jpeg_eoi_detected = 1;
                    break;
                }
            }
            if (0 == jpeg_eoi_detected) osDelay(1);
            jpeg_eoi_timeout_ms--;
        }

        if (jpeg_eoi_detected == 0) {
            uprintf("%s:%d, JPEG: EOI not detected within timeout\r\n", __FILE__, __LINE__);
            msg.ack = -1; /* indicate failure */
            route_message(&msg);
            continue;
        }

        msg.ack = 1; /* indicate success */
        msg.shared_buf.index = out_idx;  /* Return output buffer index */
        msg.shared_buf.size = jpeg_size_local;  /* Return JPEG size */
        uprintf("   [JPEG] %lums\r\n", HAL_GetTick() - start_time);
        route_message(&msg);
    }
}
