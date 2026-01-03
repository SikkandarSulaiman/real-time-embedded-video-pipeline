#ifndef MSG_QUEUE_H
#define MSG_QUEUE_H

#include <stdint.h>
#include <stddef.h>

/* Message queue handle (opaque pointer) */
typedef struct msg_queue* msg_queue_t;

/* Special timeout values (similar to FreeRTOS) */
#define MSG_QUEUE_WAIT_FOREVER  0xFFFFFFFF
#define MSG_QUEUE_NO_WAIT       0

/**
 * @brief Create a message queue
 * 
 * @param queue_depth Maximum number of messages the queue can hold
 * @param msg_size Size of each message in bytes
 * @return msg_queue_t Queue handle, or NULL on failure
 * 
 * Similar to: osMessageQueueNew() in FreeRTOS
 */
msg_queue_t msg_queue_new(size_t queue_depth, size_t msg_size);

/**
 * @brief Delete a message queue
 * 
 * @param queue Queue handle
 * 
 * Similar to: osMessageQueueDelete() in FreeRTOS
 */
void msg_queue_delete(msg_queue_t queue);

/**
 * @brief Put a message into the queue
 * 
 * @param queue Queue handle
 * @param msg_ptr Pointer to message to send
 * @param msg_prio Message priority (0 = normal, higher = higher priority) - currently unused
 * @param timeout_ms Timeout in milliseconds (MSG_QUEUE_WAIT_FOREVER or MSG_QUEUE_NO_WAIT)
 * @return int 0 on success, negative error code on failure
 * 
 * Similar to: osMessageQueuePut() in FreeRTOS
 */
int msg_queue_put(msg_queue_t queue, const void *msg_ptr, uint8_t msg_prio, uint32_t timeout_ms);

/**
 * @brief Get a message from the queue
 * 
 * @param queue Queue handle
 * @param msg_ptr Pointer to buffer to receive message
 * @param msg_prio Pointer to receive message priority (can be NULL)
 * @param timeout_ms Timeout in milliseconds (MSG_QUEUE_WAIT_FOREVER or MSG_QUEUE_NO_WAIT)
 * @return int 0 on success, negative error code on failure
 * 
 * Similar to: osMessageQueueGet() in FreeRTOS
 */
int msg_queue_get(msg_queue_t queue, void *msg_ptr, uint8_t *msg_prio, uint32_t timeout_ms);

/**
 * @brief Get the number of messages currently in the queue
 * 
 * @param queue Queue handle
 * @return size_t Number of messages in queue, or 0 if queue is NULL
 * 
 * Similar to: osMessageQueueGetCount() in FreeRTOS
 */
size_t msg_queue_get_count(msg_queue_t queue);

/**
 * @brief Get the available space in the queue
 * 
 * @param queue Queue handle
 * @return size_t Number of free slots, or 0 if queue is NULL
 * 
 * Similar to: osMessageQueueGetSpace() in FreeRTOS
 */
size_t msg_queue_get_space(msg_queue_t queue);

/**
 * @brief Reset the queue (remove all messages)
 * 
 * @param queue Queue handle
 * @return int 0 on success, negative error code on failure
 * 
 * Similar to: osMessageQueueReset() in FreeRTOS
 */
int msg_queue_reset(msg_queue_t queue);

#endif /* MSG_QUEUE_H */
