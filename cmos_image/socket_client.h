#ifndef __SOCKET_CLIENT_H__
#define __SOCKET_CLIENT_H__

#include <stdint.h>

#define SERVER_HOST "192.168.18.138"
#define SERVER_PORT 65432

int tcp_client_init(void);
int tcp_client_send_header(uint32_t frame_size);
int tcp_client_send(const void *data, uint32_t len);

int udp_client_init(void);
int udp_client_send_header(uint32_t frame_size);
int udp_client_send(const void *data, uint32_t len);

#endif /* __SOCKET_CLIENT_H__ */
