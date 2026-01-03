#include "spi_driver.h"
#include "../utils/log.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include <errno.h>
#include <string.h>
#include <poll.h>

int spi_driver_open(const char *device, uint32_t speed_hz, uint8_t bits_per_word, uint8_t mode) {
    int fd = open(device, O_RDWR);
    if (fd < 0) {
        LOG_ERROR("Failed to open SPI device %s: %s", device, strerror(errno));
        return -errno;
    }
    
    /* Set SPI mode */
    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0) {
        LOG_ERROR("Failed to set SPI mode: %s", strerror(errno));
        close(fd);
        return -errno;
    }
    
    /* Set bits per word */
    if (ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits_per_word) < 0) {
        LOG_ERROR("Failed to set bits per word: %s", strerror(errno));
        close(fd);
        return -errno;
    }
    
    /* Set max speed */
    if (ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed_hz) < 0) {
        LOG_ERROR("Failed to set SPI speed: %s", strerror(errno));
        close(fd);
        return -errno;
    }
    
    LOG_INFO("SPI device %s opened: %u Hz, %u bits, mode %u", 
             device, speed_hz, bits_per_word, mode);
    
    return fd;
}

void spi_driver_close(int fd) {
    if (fd >= 0) {
        close(fd);
        LOG_INFO("SPI device closed");
    }
}

int spi_driver_transmit(int fd, const uint8_t *data, uint32_t len, uint32_t timeout_ms) {
    (void)timeout_ms; /* Unused for now */
    
    if (fd < 0 || !data || len == 0) {
        return -EINVAL;
    }
    
    struct spi_ioc_transfer transfer = {
        .tx_buf = (unsigned long)data,
        .rx_buf = 0,
        .len = len,
        .speed_hz = 0,  /* Use default */
        .delay_usecs = 0,
        .bits_per_word = 0,  /* Use default */
        .cs_change = 0,
    };
    
    int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &transfer);
    if (ret < 0) {
        LOG_ERROR("SPI transmit failed: %s", strerror(errno));
        return -errno;
    }
    
    return ret;
}

int spi_driver_receive(int fd, uint8_t *data, uint32_t max_len, uint32_t timeout_ms) {
    if (fd < 0 || !data || max_len == 0) {
        return -EINVAL;
    }
    
    /* Poll for data availability */
    struct pollfd pfd = {
        .fd = fd,
        .events = POLLIN,
    };
    
    int poll_ret = poll(&pfd, 1, timeout_ms);
    if (poll_ret < 0) {
        return -errno;
    } else if (poll_ret == 0) {
        return -ETIMEDOUT;
    }
    
    /* Read data */
    struct spi_ioc_transfer transfer = {
        .tx_buf = 0,
        .rx_buf = (unsigned long)data,
        .len = max_len,
        .speed_hz = 0,
        .delay_usecs = 0,
        .bits_per_word = 0,
        .cs_change = 0,
    };
    
    int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &transfer);
    if (ret < 0) {
        LOG_ERROR("SPI receive failed: %s", strerror(errno));
        return -errno;
    }
    
    return ret;
}

int spi_driver_transfer(int fd, const uint8_t *tx_data, uint8_t *rx_data, uint32_t len) {
    if (fd < 0 || len == 0) {
        return -EINVAL;
    }
    
    struct spi_ioc_transfer transfer = {
        .tx_buf = (unsigned long)tx_data,
        .rx_buf = (unsigned long)rx_data,
        .len = len,
        .speed_hz = 0,
        .delay_usecs = 0,
        .bits_per_word = 0,
        .cs_change = 0,
    };
    
    int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &transfer);
    if (ret < 0) {
        LOG_ERROR("SPI transfer failed: %s", strerror(errno));
        return -errno;
    }
    
    return ret;
}
