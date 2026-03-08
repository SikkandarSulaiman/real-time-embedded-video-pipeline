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
#define SPI_CTRL_FRAME_RX_READY_PIN     2   /* P0.2 - Input from STM32 PA5 (safe GPIO, no WiFi conflict) */
#define SPI_IMAGE_FRAME_RX_READY_PIN    3   /* P0.3 - Input from STM32 PD12 (safe GPIO, no WiFi conflict) */
#define SPI_TX_READY_SIGNAL_PIN         12  /* P0.12 - Output to STM32 PD13 (safe GPIO, no WiFi conflict) */
#define SPI_SIGNAL_LOW                  0
#define SPI_SIGNAL_HIGH                 1

/**
 * Initialize GPIO interrupt handlers for frame reception
 * 
 * Sets up P0.2 to monitor falling edge (HIGH→LOW)
 * from WCEPCB control frame ready signal (STM32 PA5).
 * 
 * Also sets up P0.3 to monitor falling edge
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
