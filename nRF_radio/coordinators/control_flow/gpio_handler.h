#ifndef GPIO_HANDLER_H
#define GPIO_HANDLER_H

/**
 * @file gpio_handler.h
 * @brief GPIO interrupt handler for control and image frame reception
 * 
 * Handles GPIO interrupts when WCEPCB signals frame ready events.
 * Triggers immediate SPI reception by queuing messages to appropriate tasks.
 */

/* GPIO Pin Configuration - nRF7002 DK mapping to STM32 WCEPCB */
#define SPI_CTRL_FRAME_RX_READY_PIN     30  /* P0.30 - Input from STM32 PA5 (RF_SDN) */
#define SPI_IMAGE_FRAME_RX_READY_PIN    28  /* P0.28 - Input from STM32 PD12 (RF_RST) */
#define SPI_TX_READY_SIGNAL_PIN         23  /* P0.23 - Output to STM32 PD13 (nIRQ) */
#define SPI_SIGNAL_LOW                  0
#define SPI_SIGNAL_HIGH                 1

/**
 * Initialize GPIO interrupt handlers for frame reception
 * 
 * Sets up P0.30 (BCM GPIO 22 equivalent) to monitor falling edge (HIGH→LOW)
 * from WCEPCB control frame ready signal (STM32 PB14).
 * 
 * Also sets up P0.28 (BCM GPIO 27 equivalent) to monitor falling edge
 * from WCEPCB image data ready signal (STM32 PD12).
 * 
 * @return 0 on success, negative error code on failure
 */
int gpio_ctrl_frame_handler_init(void);

/**
 * Cleanup GPIO interrupt handlers
 */
void gpio_ctrl_frame_handler_cleanup(void);

#endif /* GPIO_HANDLER_H */
