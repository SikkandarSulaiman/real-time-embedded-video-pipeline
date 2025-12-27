#ifndef __PC_TX_H__
#define __PC_TX_H__

#define USE_TCP     1
#define SERVER_IP   "192.168.31.161"
#define SERVER_PORT 65432

#define PC_ERR (-1)
#define PC_OK (0)

#include <stdint.h>

int pc_open(int *fd);
int pc_send(int fd, uint8_t* buf, uint32_t size);
void pc_close(int fd);

#endif
