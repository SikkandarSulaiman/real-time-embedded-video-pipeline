#ifndef __SPI_H__
#define __SPI_H__

#define SPI_DEVICE "/dev/spidev0.0"
#define SPI_MODE SPI_MODE_0
#define SPI_COM_SPEED (16000000U)
#define SPI_BITS_PER_WORD (8U)

#define SPI_GPIO_HS
#define SPI_HS_BYTE (0xABU)
#define SPI_HS_SPEED (1000000U)
#define SPI_TXN_CHUNK_SIZE (4*1024U)
#define SPI_SIGNAL_PIN_WPI 11
#define SPI_SIGNAL_LOW 0
#define SPI_SIGNAL_HIGH 1

typedef enum {
    TXN_STATE_FRAME_SIZE = 0,
    TXN_STATE_FRAME_DATA,
    TXN_STATE_MAX
} TXN_STATE;

#define SPI_ERR (-1)
#define SPI_SUCCESS (0)

int spi_open(int *spi_fd);
int spi_wait_for_slave(const int spi_fd);
int spi_get_frame_size(const int spi_fd, uint32_t *frame_size);
int spi_get_buf(const int spi_fd, uint8_t *buf, uint32_t *size_ptr);
void spi_close(int spi_fd);

#endif
