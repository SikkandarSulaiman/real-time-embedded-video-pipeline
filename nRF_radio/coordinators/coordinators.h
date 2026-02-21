/**
 * Coordinators Interface for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2
 */

#ifndef COORDINATORS_H
#define COORDINATORS_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

// #define nRF_STATIC_IMAGE

/**
 * Control Flow Coordinator
 * Handles control messages and external message routing
 */
int control_flow_coordinator_init(void);
struct k_msgq* control_flow_coordinator_get_queue(void);

/**
 * Image Flow Coordinator
 * Handles image data pipeline with double-buffered SPI RX and TCP TX
 */
int image_flow_coordinator_init(void);
struct k_msgq* image_flow_coordinator_get_queue(void);

#endif /* COORDINATORS_H */
