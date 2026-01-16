/**
 * External Message Handler Interface for nRF/Zephyr
 * Handles control messages between Radio and WCEPCB
 */

#ifndef EXTERNAL_MESSAGE_HANDLER_H
#define EXTERNAL_MESSAGE_HANDLER_H

#include "message.h"

/**
 * Initialize external message handler
 */
void external_msg_handler_init(void);

/**
 * Process received external message from WCEPCB
 * @param ext_msg Message to process
 * @return -1 = error, 0 = ignored, 1 = handled (request next), 2 = response pending
 */
int external_msg_handler_process_msg(MSG_T *ext_msg);

/**
 * Handle messages in external_rx_queue (called by control flow coordinator)
 */
void handle_external_rx_queue(void);

/**
 * Periodic task for PING/UPTIME cycle (called every ~100ms)
 */
void external_msg_handler_periodic_task(void);

#endif /* EXTERNAL_MESSAGE_HANDLER_H */
