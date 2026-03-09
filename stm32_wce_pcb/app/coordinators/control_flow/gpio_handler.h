#ifndef GPIO_HANDLER_H
#define GPIO_HANDLER_H

/* GPIO pin definitions for SPI signaling */
#define SPI_CTRL_FRAME_RX_READY_PIN         GPIO_PIN_13  /* PD13 (nIRQ) - Radio TX ready (input) */
#define SPI_CTRL_FRAME_RX_READY_PORT        GPIOD
#define SPI_CTRL_FRAME_TX_READY_PIN         GPIO_PIN_5   /* PA5 (RF_SDN) - STM32 TX ready (output) */
#define SPI_CTRL_FRAME_TX_READY_PORT        GPIOA
#define SPI_IMG_FRAME_TX_READY_PIN          GPIO_PIN_12  /* PD12 (RF_RST) - Image data ready signal to Radio (output) */
#define SPI_IMG_FRAME_TX_READY_PORT         GPIOD

/* Signal levels */
#define SPI_SIGNAL_LOW                      GPIO_PIN_RESET
#define SPI_SIGNAL_HIGH                     GPIO_PIN_SET

/* Macro helpers for image data ready signaling */
#define SPI_CTRL_PIN_READY()                HAL_GPIO_WritePin(SPI_CTRL_FRAME_TX_READY_PORT, SPI_CTRL_FRAME_TX_READY_PIN, SPI_SIGNAL_LOW)
#define SPI_CTRL_PIN_RELEASE()              HAL_GPIO_WritePin(SPI_CTRL_FRAME_TX_READY_PORT, SPI_CTRL_FRAME_TX_READY_PIN, SPI_SIGNAL_HIGH)
#define SPI_IMG_PIN_READY()                 HAL_GPIO_WritePin(SPI_IMG_FRAME_TX_READY_PORT, SPI_IMG_FRAME_TX_READY_PIN, SPI_SIGNAL_LOW)
#define SPI_IMG_PIN_RELEASE()               HAL_GPIO_WritePin(SPI_IMG_FRAME_TX_READY_PORT, SPI_IMG_FRAME_TX_READY_PIN, SPI_SIGNAL_HIGH)

/**
 * GPIO EXTI Callback for control frame ready interrupt
 * Called from HAL_GPIO_EXTI_IRQHandler when Radio signals data ready
 */
void ctrl_frame_rx_available_isr(void);

/**
 * Initialize GPIO handler for control frame interrupts
 * Sets up PD13 as interrupt input for Radio TX ready signal
 */
void gpio_ctrl_frame_handler_init(void);

#endif /* GPIO_HANDLER_H */
