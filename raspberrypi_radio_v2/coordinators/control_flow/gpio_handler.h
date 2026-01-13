#ifndef GPIO_HANDLER_H
#define GPIO_HANDLER_H

/**
 * @file gpio_handler.h
 * @brief GPIO interrupt handler for control frame reception
 * 
 * Handles GPIO interrupt when WCEPCB signals control frame ready.
 * Triggers immediate SPI reception by queuing PARAM_EXEC_RECV_QUEUE to SPI channel.
 */

/* GPIO Pin Configuration - Single source of truth */
#define CTRL_FRAME_RX_AVAILABLE_PIN_WPI    3   /* WiringPi pin 3 (BCM GPIO 22, Physical 15) - Input from STM32 PB14 */
#define SPI_CTRL_TX_READY_PIN_WPI          11  /* WiringPi pin 11 (BCM GPIO 7, Physical 26) - Output to STM32 PD13 */
#define SPI_SIGNAL_LOW                     0
#define SPI_SIGNAL_HIGH                    1

/**
 * Initialize GPIO interrupt handler for control frame reception
 * 
 * Sets up wiringPi pin 3 (BCM GPIO 22, Physical pin 15) to monitor
 * negative edge (HIGH→LOW) from WCEPCB control frame ready signal.
 * 
 * @return 0 on success, -1 on failure
 */
int gpio_ctrl_frame_handler_init(void);

/**
 * Cleanup GPIO interrupt handler
 */
void gpio_ctrl_frame_handler_cleanup(void);

#endif /* GPIO_HANDLER_H */
