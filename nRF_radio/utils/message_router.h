/**
 * Message Router for nRF/Zephyr
 * Centralized message routing - matches Raspberry Pi radio_v2
 */

#ifndef MESSAGE_ROUTER_H
#define MESSAGE_ROUTER_H

#include "message.h"

/**
 * @brief Route a message based on ack field and origin
 *
 * ack == 0  -> route to dest_task queue
 * ack != 0  -> route back to src_task queue
 *
 * @param msg Pointer to message to route (copied into destination queue)
 * @return int 0 on success, negative on failure
 */
int route_message(MSG_T *msg);

#endif /* MESSAGE_ROUTER_H */
