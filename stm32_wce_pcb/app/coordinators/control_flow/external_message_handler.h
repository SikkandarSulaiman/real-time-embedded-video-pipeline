#ifndef EXTERNAL_MESSAGE_HANDLER_H
#define EXTERNAL_MESSAGE_HANDLER_H

#include "message.h"
#include "cmsis_os.h"

/**
 * Process external message received from peer device
 * 
 * @param ext_msg Pointer to external message in shared buffer
 * @return 1 if response needs to be sent, 0 otherwise, -1 on error
 */
int process_external_msg(MSG_T *ext_msg);

/**
 * Send response message back through SPI channel
 * 
 * @param buffer_index Shared buffer index containing the response
 * @return 0 on success, -1 on error
 */
int send_response_via_spi(uint8_t buffer_index);

/**
 * Initialize uptime request timer (starts after first response sent)
 */
void init_uptime_request_timer(void);

#endif /* EXTERNAL_MESSAGE_HANDLER_H */
