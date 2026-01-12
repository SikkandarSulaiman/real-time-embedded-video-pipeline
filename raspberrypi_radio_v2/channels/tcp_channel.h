#ifndef TCP_CHANNEL_H
#define TCP_CHANNEL_H

#include "../utils/msg_queue.h"
#include <stdint.h>
#include <stdbool.h>

/* TCP channel configuration */
#define TCP_RECEIVER_IP         "192.168.31.161"
#define TCP_RECEIVER_PORT       65432
#define TCP_AUTO_RECONNECT     true

/* Setup TCP channel with defaults */
int tcp_channel_setup(void);

/* Initialize TCP channel (setup + start workers) - synchronous */
int tcp_channel_init(void);

/* Message queue-only worker interface */
msg_queue_t channel_tcp_get_task_queue(void);
int channel_tcp_start_workers(void);
int channel_tcp_stop_workers(void);
int channel_tcp_workers_running(void);

#endif /* TCP_CHANNEL_H */
