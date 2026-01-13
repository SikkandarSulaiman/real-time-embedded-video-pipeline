#ifndef EXTERNAL_MESSAGE_HANDLER_H
#define EXTERNAL_MESSAGE_HANDLER_H

#include "message.h"
#include <stdbool.h>

/**
 * Process external message received from peer device
 * 
 * @param ext_msg Pointer to external message in shared buffer
 * @return 1 if message handled and should request next,
 *         2 if response needs to be sent back,
 *         0 if waiting for more processing,
 *         -1 on error
 */
int process_external_msg(MSG_T *ext_msg);

/**
 * Handle external RX queue processing
 * Dequeues message from external_rx_queue and processes it
 * 
 * @return 1 if message processed successfully,
 *         2 if response needs to be sent back (response in external_tx_queue),
 *         0 if queue was empty,
 *         -1 on error
 */
int handle_external_rx_queue(void);

/**
 * Initialize external message handler state
 */
void external_msg_handler_init(void);

/**
 * Set started state for external message handler
 * When started, begins PING handshake with WCEPCB
 * 
 * @param started true to start PING cycle, false to stop
 */
void external_msg_handler_set_started(bool started);

/**
 * Periodic task to handle PING/UPTIME message cycle
 * Should be called regularly (e.g., every 100ms) when coordinator is running
 */
void external_msg_handler_periodic_task(void);

#endif /* EXTERNAL_MESSAGE_HANDLER_H */
