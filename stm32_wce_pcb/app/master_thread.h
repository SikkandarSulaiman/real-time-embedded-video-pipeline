#ifndef MASTER_THREAD_H
#define MASTER_THREAD_H

#include "cmsis_os2.h"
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

/* Global event flags handle */
extern osEventFlagsId_t master_event_flags;

/* Message queues for master/worker handoff */
extern osMessageQueueId_t master_msg_queue;
extern osMessageQueueId_t capture_msg_queue;
extern osMessageQueueId_t jpeg_msg_queue;
extern osMessageQueueId_t tx_msg_queue;

/* Thread entry points */
void MasterThread(void *argument);
void MasterMsgPumpThread(void *argument);
void CaptureThread(void *argument);
void JpegThread(void *argument);
void TxThread(void *argument);

#endif /* MASTER_THREAD_H */

