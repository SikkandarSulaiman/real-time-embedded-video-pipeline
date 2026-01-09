#ifndef MESSAGE_ROUTER_H
#define MESSAGE_ROUTER_H

#include "message.h"
#include "cmsis_os.h"

/**
 * @brief Route a message based on ack field
 * 
 * If ack == 0: Route to dest_task queue
 * If ack != 0: Route back to src_task queue (response/acknowledgment)
 * 
 * @param msg Pointer to message to route
 * @return int 0 on success, -1 on failure
 */
int route_message(const MSG_T *msg);

/**
 * @brief Initialize message router
 * Must be called after all task queues are created
 * 
 * @return int 0 on success, -1 on failure
 */
int message_router_init(void);

#endif /* MESSAGE_ROUTER_H */
