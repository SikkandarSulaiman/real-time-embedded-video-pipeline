#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "main.h"
#include "pc_tx.h"

#define CHUNK_SIZE (16*1024)

struct sockaddr_in server_addr;

int pc_open(int *fd) {
#if USE_TCP == 1
    *fd = socket(AF_INET, SOCK_STREAM, 0);
#else
    *fd = socket(AF_INET, SOCK_DGRAM, 0);
#endif
    if (*fd < 0) {
        perror(USE_TCP == 1 ? "TCP socket creation" : "UDP socket creation");
        return PC_ERR;
    }

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    if (inet_pton(AF_INET, SERVER_IP, &server_addr.sin_addr) <= 0) {
        perror("inet_pton");
        close(*fd);
        return PC_ERR;
    }
#if USE_TCP == 1
    if (connect(*fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("TCP connect");
        close(*fd);
        return PC_ERR;
    }
#endif
    return PC_OK;
}

int pc_send(int fd, uint8_t* buf, uint32_t size) {
    uint32_t sent_bytes = 0;
    uint8_t size_to_bytes[3] = {0};

    size_to_bytes[0] = (size >> 16) & 0xFF;
    size_to_bytes[1] = (size >> 8) & 0xFF;
    size_to_bytes[2] = size & 0xFF;

#if USE_TCP == 1
    sent_bytes = send(fd, size_to_bytes, 3, 0);
    if (sent_bytes != 3) {
        perror("send frame size (TCP)");
        close(fd);
        return PC_ERR;
    }

    sent_bytes = send(fd, buf, size, 0);
    if (sent_bytes < 0) {
        perror("chunk send (TCP)");
        close(fd);
        return PC_ERR;
    } else {
        printf("Sent %u bytes to PC\n", sent_bytes);
    }
#else
    uint32_t tx_len = 0;
    uint32_t total_sent_bytes = 0;
    
    sent_bytes = sendto(fd, size_to_bytes, 3, 0, (struct sockaddr*)&server_addr, sizeof(server_addr));
    if (sent_bytes != 3) {
        perror("send frame size (UDP)");
        close(fd);
        return PC_ERR;
    }
    usleep(100*1000);

    while (total_sent_bytes < size) {
        tx_len = (size - total_sent_bytes) > CHUNK_SIZE ? CHUNK_SIZE : (size - total_sent_bytes);
        sent_bytes = sendto(fd, buf + total_sent_bytes, tx_len, 0, (struct sockaddr*)&server_addr, sizeof(server_addr));
        if (sent_bytes < 0) {
            perror("chunk send (UDP)");
            close(fd);
            return PC_ERR;
        }
        total_sent_bytes += sent_bytes;
    }
    sent_bytes = total_sent_bytes;

    printf("Sent total %u bytes to %s:%d\n", sent_bytes, SERVER_IP, SERVER_PORT);
#endif
    return PC_OK;
}

void pc_close(int fd) {
    close(fd);
}
