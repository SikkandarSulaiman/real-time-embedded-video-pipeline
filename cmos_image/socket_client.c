#include "socket_client.h"
#include "utils.h"

#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(socket_client, LOG_LEVEL_INF);

int sock;
int tcp_sock;
volatile uint32_t rxbuf = 0;
uint32_t g_frame_size = 0;
uint8_t g_pkt_count = 0;
uint8_t g_pkt_num = 0;

int tcp_client_init(void)
{
    struct sockaddr_in server_addr;

    tcp_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tcp_sock < 0) {
        LOG_ERR("Failed to create socket");
        return -1;
    }

    getsockopt(tcp_sock, SOL_SOCKET, SO_RCVBUF, &rxbuf, sizeof(rxbuf));
    LOG_INF("TCP socket receive buffer size: %d bytes", rxbuf);

    rxbuf = 4096;
    setsockopt(tcp_sock, SOL_SOCKET, SO_RCVBUF, &rxbuf, sizeof(rxbuf));
    LOG_INF("TCP socket receive buffer size set to: %d bytes", rxbuf);

    getsockopt(tcp_sock, SOL_SOCKET, SO_RCVBUF, &rxbuf, sizeof(rxbuf));
    LOG_INF("TCP socket receive buffer size after setting: %d bytes", rxbuf);

    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    inet_pton(AF_INET, SERVER_HOST, &server_addr.sin_addr);

    if (connect(tcp_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        LOG_ERR("TCP connection failed");
        return -1;
    }

    return 0;
}

int tcp_client_send_header(uint32_t frame_size)
{
    typedef union {
        uint8_t bytes[4];
        uint32_t frame_size;
    } data_t;

    data_t data;
    data.frame_size = frame_size;

    int ret = send(tcp_sock, data.bytes, 4, 0);
    if (ret < 0) {
        LOG_ERR("Failed to send header: %d", errno);
        return -1;
    }

    return ret;
}

int tcp_client_send(const void *data, uint32_t len)
{
    uint32_t total_sent = 0;
    const uint8_t *p = (const uint8_t *)data;

    while (total_sent < len) {
        int ret = send(tcp_sock, p + total_sent, len - total_sent, 0);
        if (ret < 0) {
            LOG_ERR("Failed to send data: %d", errno);
            return -1;
        }
        total_sent += ret;
    }
    return total_sent;
}

int udp_client_init(void)
{
    struct sockaddr_in server_addr;
    int sndbuf = 0;
    socklen_t optlen = sizeof(sndbuf);

    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        LOG_ERR("Failed to create socket");
        return -1;
    }

    // Get current send buffer size
    getsockopt(sock, SOL_SOCKET, SO_SNDBUF, &sndbuf, optlen);
    LOG_INF("UDP socket send buffer size: %d bytes", sndbuf);

    // Set send buffer size to max (e.g., 65536 bytes)
    sndbuf = 4096;
    setsockopt(sock, SOL_SOCKET, SO_SNDBUF, &sndbuf, optlen);
    LOG_INF("UDP socket send buffer size set to: %d bytes", sndbuf);

    // Verify send buffer size
    getsockopt(sock, SOL_SOCKET, SO_SNDBUF, &sndbuf, optlen);
    LOG_INF("UDP socket send buffer size after setting: %d bytes", sndbuf);

    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    inet_pton(AF_INET, SERVER_HOST, &server_addr.sin_addr);

    return 0;
}

int udp_client_send_header(uint32_t frame_size)
{
    typedef union {
        uint8_t bytes[4];
        uint32_t frame_size;
    } data_t;
    struct sockaddr_in server_addr;
    socklen_t addr_len = sizeof(server_addr);
    uint8_t total_sent = 0;

    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    inet_pton(AF_INET, SERVER_HOST, &server_addr.sin_addr);

    data_t data;
    data.frame_size = frame_size;

    while (total_sent < 4) {
        int ret = sendto(sock, data.bytes, 4, 0, (struct sockaddr *)&server_addr, addr_len);
        if (ret < 0) {
            LOG_ERR("Failed to send data: %d", errno);
            return -1;
        }
        total_sent += ret;
    }

    return total_sent;
}

int udp_client_send(const void *data, uint32_t len)
{
    uint32_t total_sent = 0;
    const uint8_t *p = (const uint8_t *)data;
    struct sockaddr_in server_addr;
    socklen_t addr_len = sizeof(server_addr);

    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);
    inet_pton(AF_INET, SERVER_HOST, &server_addr.sin_addr);

    while (total_sent < len) {
        int ret = sendto(sock, p + total_sent, len - total_sent, 0,
                         (struct sockaddr *)&server_addr, addr_len);
        if (ret < 0) {
            LOG_ERR("Failed to send data: %d", errno);
            return -1;
        }
        total_sent += ret;
    }
    return total_sent;
}
