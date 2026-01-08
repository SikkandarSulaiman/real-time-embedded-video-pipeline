#ifndef IMAGE_FLOW_COORDINATOR_H
#define IMAGE_FLOW_COORDINATOR_H

#include "cmsis_os2.h"
#include "message.h"
#include <stdint.h>

/* Event Flags for synchronization */
#define EVT_CAPTURE_DONE     (1 << 1)
#define EVT_JPEG_DONE        (1 << 3)
#define EVT_TX_DONE          (1 << 5)

/* Buffer sizes */
#define FRAME_BUFFER_COUNT   2
#define FRAME_BUFFER_SIZE    (320 * 240 * 2) // QVGA YUV422
#define JPEG_BUFFER_COUNT    2
#define JPEG_BUFFER_SIZE     (48 * 1024)

/* Shared buffers - owned by IFC, accessed by workers */
extern uint8_t framebuffer[FRAME_BUFFER_COUNT][FRAME_BUFFER_SIZE];
extern uint8_t jpeg_buffer[JPEG_BUFFER_COUNT][JPEG_BUFFER_SIZE];
extern uint32_t jpeg_sizes[JPEG_BUFFER_COUNT];

/* Global event flags handle */
extern osEventFlagsId_t ifc_event_flags;

/* Message queues for IFC/worker handoff */
extern osMessageQueueId_t ifc_msg_queue;
extern osMessageQueueId_t capture_msg_queue;
extern osMessageQueueId_t jpeg_msg_queue;
extern osMessageQueueId_t spi_channel_queue;

/* Thread entry points */
void ImageFlowCoordinator(void *argument);
void CaptureThread(void *argument);
void JpegThread(void *argument);
void SpiChannelThread(void *argument);

#endif /* IMAGE_FLOW_COORDINATOR_H */

