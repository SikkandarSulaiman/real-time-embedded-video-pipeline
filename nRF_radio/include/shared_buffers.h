/**
 * Shared Buffers for nRF/Zephyr
 * Centralized memory management for image data pipeline
 */

#ifndef SHARED_BUFFERS_H
#define SHARED_BUFFERS_H

#include <stdint.h>

/* Shared buffer IDs */
#define SHARED_BUF_IMG0              0U
#define SHARED_BUF_IMG1              1U
#define SHARED_BUF_COUNT             2U

/* Buffer sizes */
#define SHARED_IMG_SIZE      (4U * 1024U)  /* 4KB chunks for image pipeline */

/**
 * Initialize shared buffer system
 */
void shared_buffers_init(void);

/**
 * Get pointer to shared buffer by ID
 * @param id Buffer ID (SHARED_BUF_*)
 * @return Pointer to buffer, or NULL if invalid ID
 */
uint8_t *shared_buf_get(uint8_t id);

/**
 * Get size of shared buffer by ID
 * @param id Buffer ID (SHARED_BUF_*)
 * @return Size in bytes, or 0 if invalid ID
 */
uint32_t shared_buf_get_size(uint8_t id);

#endif /* SHARED_BUFFERS_H */
