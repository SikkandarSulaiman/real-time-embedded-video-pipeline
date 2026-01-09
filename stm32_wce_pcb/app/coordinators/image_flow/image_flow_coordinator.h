#ifndef IMAGE_FLOW_COORDINATOR_H
#define IMAGE_FLOW_COORDINATOR_H

#include "cmsis_os2.h"
#include "message.h"
#include <stdint.h>

/* Event Flags for synchronization */
#define EVT_CAPTURE_DONE     (1 << 1)
#define EVT_JPEG_DONE        (1 << 3)
#define EVT_TX_DONE          (1 << 5)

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

