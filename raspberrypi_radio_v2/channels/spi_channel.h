#ifndef SPI_CHANNEL_H
#define SPI_CHANNEL_H

#include "../utils/msg_queue.h"
#include <stdint.h>

/* SPI channel configuration */
typedef struct {
    const char *device;
    uint32_t speed_hz;
    uint8_t bits_per_word;
    uint8_t mode;
    int gpio_signal_pin;
} spi_config_t;

/* Default SPI configuration */
#define SPI_DEFAULT_CONFIG { \
    .device = "/dev/spidev0.0", \
    .speed_hz = 8000000, \
    .bits_per_word = 8, \
    .mode = 0, \
    .gpio_signal_pin = -1, \
}

/* Setup SPI channel with configuration */
int spi_channel_setup(const spi_config_t *config);

/* Initialize SPI channel (setup + start workers) - synchronous */
int spi_channel_init(const spi_config_t *config);

/* Message queue-only worker interface */
msg_queue_t channel_spi_get_task_queue(void);
int channel_spi_start_workers(void);
int channel_spi_stop_workers(void);
int channel_spi_workers_running(void);

#endif /* SPI_CHANNEL_H */
