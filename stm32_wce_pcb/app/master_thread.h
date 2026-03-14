#ifndef MASTER_THREAD_H
#define MASTER_THREAD_H

#include "cmsis_os2.h"
#include <stdint.h>

/* Event Flags for synchronization */
#define EVT_CAPTURE_START    (1 << 0)
#define EVT_CAPTURE_DONE     (1 << 1)
#define EVT_JPEG_START       (1 << 2)
#define EVT_JPEG_DONE        (1 << 3)
#define EVT_TX_START         (1 << 4)
#define EVT_TX_DONE          (1 << 5)

/* Buffer sizes */
#define FRAME_HEADER_SIZE    3
#define FRAME_BUFFER_COUNT   2
#define FRAME_BUFFER_SIZE    (320 * 240 * 2) // QVGA YUV422
#define JPEG_BUFFER_COUNT    2
#define JPEG_BUFFER_SIZE     (123 * 1024)
#define JPEG_TX_BUFFER_SIZE  (JPEG_BUFFER_SIZE + FRAME_HEADER_SIZE)

/* Global event flags handle */
extern osEventFlagsId_t master_event_flags;

/* Pointers to buffers currently being used by workers */
extern volatile uint8_t *current_capture_buf;
extern volatile uint8_t *current_jpeg_src_buf;
extern volatile uint8_t *current_jpeg_dst_buf;
extern volatile uint8_t *current_tx_buf;
extern volatile uint32_t current_jpeg_size;
extern volatile uint32_t current_tx_size;

/* Thread entry points */
void MasterThread(void *argument);
void CaptureThread(void *argument);
void JpegThread(void *argument);
void TxThread(void *argument);

#endif /* MASTER_THREAD_H */

