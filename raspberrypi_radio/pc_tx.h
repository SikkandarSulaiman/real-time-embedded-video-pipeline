#ifndef __PC_TX_H__
#define __PC_TX_H__

#define SERVER_IP   "172.20.10.3"
#define SERVER_PORT 65432

#define PC_ERR (-1)
#define PC_OK (0)

#include <stdint.h>

int pc_open(int *fd);
int pc_send(int fd, uint8_t* buf, uint32_t size);
void pc_close(int fd);

#endif
