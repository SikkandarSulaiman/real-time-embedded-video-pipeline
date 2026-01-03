#ifndef CHANNEL_API_H
#define CHANNEL_API_H

#include <stdint.h>
#include <stdbool.h>

/* Channel types */
enum channel_kind {
    CHANNEL_SPI = 0,
    CHANNEL_WIFI,
    CHANNEL_UDP,
    CHANNEL_TCP,
};

/* Channel callback for received data */
typedef void (*channel_rx_callback_t)(const uint8_t *data, uint32_t len, void *user_data);

/* Channel structure */
typedef struct {
    int (*open)(void);
    int (*close)(void);
    int (*send)(const uint8_t *data, uint32_t len, uint32_t timeout_ms);
    int (*recv)(uint8_t *data, uint32_t max_len, uint32_t *out_len, uint32_t timeout_ms);
    bool (*is_ready)(void);
    int (*ioctl)(uint32_t cmd, void *arg);
} channel_t;

/* Helper macros */
#define CHANNEL_OPEN(ch)            ((ch)->open ? (ch)->open() : -1)
#define CHANNEL_CLOSE(ch)           ((ch)->close ? (ch)->close() : -1)
#define CHANNEL_SEND(ch, d, l, t)   ((ch)->send ? (ch)->send(d, l, t) : -1)
#define CHANNEL_RECV(ch, d, ml, ol, t) ((ch)->recv ? (ch)->recv(d, ml, ol, t) : -1)
#define CHANNEL_IS_READY(ch)        ((ch)->is_ready ? (ch)->is_ready() : false)

#endif /* CHANNEL_API_H */
