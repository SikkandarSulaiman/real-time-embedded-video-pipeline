#ifndef MESSAGE_ROUTER_H
#define MESSAGE_ROUTER_H

#include "../common/message/message.h"

/**
 * @brief Route a message based on ack field.
 *
 * ack == 0  -> route to dest_id queue
 * ack != 0  -> route back to src_id queue
 *
 * @param msg Pointer to message to route (copied into destination queue)
 * @return int 0 on success, negative on failure
 */
int route_message(MSG_PTR msg);

#endif /* MESSAGE_ROUTER_H */
