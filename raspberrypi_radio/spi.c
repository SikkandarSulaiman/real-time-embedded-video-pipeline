#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <error.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>

#include <wiringPi.h>

#include "spi.h"

static uint8_t posedge_detected = 1;
void slave_posedge_isr(void) {
    posedge_detected = 1;
}

int spi_open(int *spi_fd) {
    uint8_t mode = SPI_MODE;
    uint8_t bits_per_word = SPI_BITS_PER_WORD;
    uint32_t max_speed = SPI_COM_SPEED;

    *spi_fd = open(SPI_DEVICE, O_RDWR);
    if (*spi_fd < 0) {
        perror("open spi file descriptor");
        return SPI_ERR;
    }

    if (ioctl(*spi_fd, SPI_IOC_WR_MODE, &mode) < 0) {
        perror("spi set mode");
        return SPI_ERR;
    }

    if (ioctl(*spi_fd, SPI_IOC_WR_BITS_PER_WORD, &bits_per_word) < 0) {
        perror("spi set bits per word");
        return SPI_ERR;
    }

    if (ioctl(*spi_fd, SPI_IOC_WR_MAX_SPEED_HZ, &max_speed) < 0) {
        perror("spi set mode");
        return SPI_ERR;
    }

#ifdef SPI_GPIO_HS
    if (-1 == wiringPiSetup()) {
        perror("wiringPi init");
        return SPI_ERR;
    }

    pinMode(SPI_SIGNAL_PIN_WPI, INPUT);

    if (-1 == wiringPiISR(SPI_SIGNAL_PIN_WPI, INT_EDGE_RISING, &slave_posedge_isr)) {
        perror("wiringPi ISR setup");
        return SPI_ERR;
    }
#endif

    return SPI_SUCCESS;
}

int spi_wait_for_slave_release(const int spi_fd) {
  while (digitalRead(SPI_SIGNAL_PIN_WPI) != SPI_SIGNAL_HIGH) {
    usleep(1);
   }
  return 0;
}

int spi_wait_for_slave_ready(const int spi_fd) {
#ifdef SPI_GPIO_HS
    uint32_t wait_time_us = 0U;
    uint32_t timeout = 1000000U;
    
    while (1) {
        int pin_low = (digitalRead(SPI_SIGNAL_PIN_WPI) == SPI_SIGNAL_LOW);
        int edge_ok = (wait_time_us >= timeout) || posedge_detected;
        
        if (pin_low && edge_ok) break;
        
        usleep(1);
        wait_time_us++;
    }
    posedge_detected = 0;
#else
    uint8_t tx = 0xCDU;
    uint8_t rx = 0x00U;
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)&tx,
        .rx_buf = (unsigned long)&rx,
        .speed_hz = SPI_HS_SPEED,
        .len = 1,
    };

    while (1) {
        if (ioctl(spi_fd, SPI_IOC_MESSAGE(1), &tr) < 0) {
            perror("spi hsndshake transfer");
            return SPI_ERR;
        }

        if (rx == SPI_HS_BYTE) {
            break;
        }
        usleep(1);
    }
#endif
    return SPI_SUCCESS;
}

int spi_get_frame_size(const int spi_fd, uint32_t *frame_size) {
    int ret_val = SPI_ERR;
    uint8_t tx[3] = {0x00};
    uint8_t rx[3] = {0x00};
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)tx,
        .rx_buf = (unsigned long)rx,
        .speed_hz = SPI_HS_SPEED,
        .len = 3,
    };

    (void)spi_wait_for_slave_ready(spi_fd);
    ret_val = ioctl(spi_fd, SPI_IOC_MESSAGE(1), &tr);
    if (ret_val < 0) {
        perror("spi get frame size");
        return SPI_ERR;
    }
    // (void)spi_wait_for_slave_release(spi_fd);
    *frame_size = (rx[0] << 16) | (rx[1] << 8) | rx[2];

    return SPI_SUCCESS;
}

int spi_get_buf(const int spi_fd, uint8_t *buf, uint32_t *size_ptr) {
    uint8_t tx_data[SPI_TXN_CHUNK_SIZE] = {0x00U};
    uint32_t offset = 0U;
    uint32_t txn_len = 0U;
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)tx_data,
        .speed_hz = SPI_COM_SPEED
    };

    while (offset < *size_ptr) {
        txn_len = ((*size_ptr - offset) > SPI_TXN_CHUNK_SIZE) ? SPI_TXN_CHUNK_SIZE : (*size_ptr - offset);
        tr.rx_buf = (unsigned long)(buf + offset);
        tr.len = txn_len;
        (void)spi_wait_for_slave_ready(spi_fd);
        if (ioctl(spi_fd, SPI_IOC_MESSAGE(1), &tr) < 0) {
            perror("spi frame data recv");
            return SPI_ERR;
        }
	    // (void)spi_wait_for_slave_release(spi_fd);
        offset += txn_len;
    }

    *size_ptr = offset;
    return SPI_SUCCESS;
}

void spi_close(int spi_fd) {
    close(spi_fd);
}
