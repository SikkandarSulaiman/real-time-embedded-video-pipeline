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
#define FRAME_BUFFER_SIZE    (320 * 240 * 2) // QVGA YUV422
#define JPEG_BUFFER_SIZE     (64 * 1024)

typedef struct {
    uint8_t *data;
    uint32_t size;
} buffer_t;

/* Global event flags handle */
extern osEventFlagsId_t master_event_flags;

/* Global buffers (managed by master) */
extern uint8_t framebuffer[3][FRAME_BUFFER_SIZE];
extern uint8_t jpeg_buffer[2][JPEG_BUFFER_SIZE];
extern uint32_t jpeg_sizes[2];

/* Thread entry points */
void MasterThread(void *argument);
void CaptureThread(void *argument);
void JpegThread(void *argument);
void TxThread(void *argument);

#endif /* MASTER_THREAD_H */
