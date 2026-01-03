#ifndef SPI_DRIVER_H
#define SPI_DRIVER_H

#include <stdint.h>

/* Open SPI device */
int spi_driver_open(const char *device, uint32_t speed_hz, uint8_t bits_per_word, uint8_t mode);

/* Close SPI device */
void spi_driver_close(int fd);

/* Transmit data */
int spi_driver_transmit(int fd, const uint8_t *data, uint32_t len, uint32_t timeout_ms);

/* Receive data (with timeout) */
int spi_driver_receive(int fd, uint8_t *data, uint32_t max_len, uint32_t timeout_ms);

/* Bidirectional transfer */
int spi_driver_transfer(int fd, const uint8_t *tx_data, uint8_t *rx_data, uint32_t len);

#endif /* SPI_DRIVER_H */
