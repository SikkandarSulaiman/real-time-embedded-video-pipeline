#ifndef CONTROL_FLOW_COORDINATOR_H
#define CONTROL_FLOW_COORDINATOR_H

#include "cmsis_os.h"
#include "message.h"

/* Control Flow Coordinator thread entry point */
void ControlFlowCoordinator(void *argument);

/* External queue handles */
extern osMessageQueueId_t cfc_msg_queue;
extern osMessageQueueId_t spi_channel_queue;
extern osMessageQueueId_t external_rx_queue;
extern osMessageQueueId_t external_tx_queue;

#endif /* CONTROL_FLOW_COORDINATOR_H */
