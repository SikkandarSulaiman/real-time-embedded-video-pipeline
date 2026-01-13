#ifndef EXTERNAL_MESSAGE_HANDLER_H
#define EXTERNAL_MESSAGE_HANDLER_H

#include "message.h"
#include "cmsis_os.h"
#include <stdbool.h>

/**
 * Initialize external message handler state
 */
void external_msg_handler_init(void);

/**
 * Set started state for external message handler
 * When started, begins PING cycle to establish connection with Radio
 */
void external_msg_handler_set_started(bool started);

/**
 * Periodic task to handle PING/UPTIME message cycle
 * Should be called every 100ms from CFC thread
 */
void external_msg_handler_periodic_task(void);

/**
 * Handle external RX queue processing
 * Dequeues messages from external_rx_queue and processes them
 * 
 * @return 1 if message processed, 0 if queue empty, -1 on error
 */
int handle_external_rx_queue(void);

/**
 * Process external message received from Radio
 * 
 * @param ext_msg Pointer to external message
 * @return 2 if response needs to be sent, 1 if handled, 0 if no action, -1 on error
 */
int process_external_msg(MSG_T *ext_msg);

#endif /* EXTERNAL_MESSAGE_HANDLER_H */
