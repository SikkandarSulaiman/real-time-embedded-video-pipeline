#ifndef GPIO_HANDLER_H
#define GPIO_HANDLER_H

#include <stdint.h>

/* GPIO pin definitions for SPI signaling */
#define CTRL_FRAME_RX_AVAILABLE_PIN     GPIO_PIN_13  /* PD13 - Radio TX ready (input) */
#define CTRL_FRAME_RX_AVAILABLE_PORT    GPIOD
#define SPI_CTRL_TX_READY_PIN           GPIO_PIN_5   /* PA5 - STM32 TX ready (output) */
#define SPI_CTRL_TX_READY_PORT          GPIOA

/* Signal levels */
#define SPI_SIGNAL_LOW                  GPIO_PIN_RESET
#define SPI_SIGNAL_HIGH                 GPIO_PIN_SET

/**
 * Initialize GPIO handler for control frame interrupts
 * Sets up PD13 as interrupt input for Radio TX ready signal
 */
void gpio_ctrl_frame_handler_init(void);

#endif /* GPIO_HANDLER_H */
