#ifndef SHARED_BUFFERS_H
#define SHARED_BUFFERS_H

#include <stdint.h>

/* Buffer sizes */
#define FRAME_BUFFER_COUNT   2
#define FRAME_BUFFER_SIZE    (320 * 240 * 2) // QVGA YUV422
#define JPEG_BUFFER_COUNT    2
#define JPEG_BUFFER_SIZE     (48 * 1024)

/* Shared buffer IDs */
typedef enum {
    SHARED_BUF_CTRL_RX = 0,
    SHARED_BUF_CTRL_TX,
    SHARED_BUF_FRAME0,
    SHARED_BUF_FRAME1,
    SHARED_BUF_JPEG0,
    SHARED_BUF_JPEG1,
    SHARED_BUF_MAX
} SHARED_BUF_ID_T;

/**
 * @brief Get pointer to shared buffer by ID
 * @param id Buffer ID (SHARED_BUF_CTRL, SHARED_BUF_JPEG0, etc.)
 * @return uint8_t* Pointer to buffer, or NULL if invalid ID
 */
uint8_t *shared_buf_get(uint8_t id);

/**
 * @brief Get size of shared buffer by ID
 * @param id Buffer ID
 * @return uint32_t Size of buffer in bytes, or 0 if invalid
 */
uint32_t shared_buf_get_size(uint8_t id);

#endif /* SHARED_BUFFERS_H */
