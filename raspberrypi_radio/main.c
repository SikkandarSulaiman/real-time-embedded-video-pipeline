#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <string.h>
#include <time.h>

#include "main.h"
#include "spi.h"
#include "pc_tx.h"

static void peek_buffer(uint8_t *buf, uint32_t size);
int save_image(const uint8_t *image_data, uint32_t size);
int get_image(const int spi_fd, uint8_t *rx_data, uint32_t *rx_size);

static void peek_buffer(uint8_t *buf, uint32_t size) {
    uint32_t i = 0;

    for (; i < 10; i++)
    {
        printf("%02X ", buf[i]);
    }
    printf("\n");
    for (i = size - 21; i < size - 1; i++)
    {
        printf("%02X ", buf[i]);
    }
    printf("\n");
}

int save_image(const uint8_t *image_data, uint32_t size) {
    char filename[256];
    time_t now = time(NULL);
    FILE *fp = NULL;
    static uint16_t saved_images_count = 0U;
    
    snprintf(filename, sizeof(filename), "../../cam_samples/rpi_output_image_%ld_%03d.bin", now, ++saved_images_count);
    fp = fopen(filename, "wb");
    if (NULL == fp) {
        perror("fopen bin file");
        return ERR;
    }
    fwrite(image_data, 1, size, fp);
    fclose(fp);
    printf("Image saved as %s\n", filename);

    return SUCCESS;
}

int get_frame(const int spi_fd, uint8_t *rx_data, uint32_t *rx_size_ptr) {
    double txn_time = 0.0;
    struct timespec txn_tic = {0};
    struct timespec txn_toc = {0};

#ifdef CONTINUOUS_MODE_RX
    // check if there is a valid image in leftover data
#endif

#ifdef SNAPSHOT_MODE_RX
    (void)spi_wait_for_slave(spi_fd);
    if (spi_get_frame_size(spi_fd, rx_size_ptr) < SPI_SUCCESS) {
        return ERR;
    }
    if (*rx_size_ptr > MAX_JPEG_FRAME_SIZE) {
        fprintf(stderr, "Image frame size is greater than expected\r\n");
        goto ERR_FRAME_SIZE;
    }
    else if (*rx_size_ptr < MIN_JPEG_FRAME_SIZE) {
        fprintf(stderr, "Image frame size is lesser than expected\r\n");
        goto ERR_FRAME_SIZE;
    }
    printf("Image size: %u bytes\n", *rx_size_ptr);
#else
    rx_size = RX_BUFFER_SIZE;
#endif

    clock_gettime(CLOCK_MONOTONIC, &txn_tic);
    if (spi_get_buf(spi_fd, rx_data, rx_size_ptr) < SPI_SUCCESS) {
        return ERR;
    }
    clock_gettime(CLOCK_MONOTONIC, &txn_toc);
    txn_time = (txn_toc.tv_sec - txn_tic.tv_sec) + (txn_toc.tv_nsec - txn_tic.tv_nsec) / 1e9;
    printf("Received %u bytes in %.4f seconds.\n", *rx_size_ptr, txn_time);

    peek_buffer(rx_data, *rx_size_ptr);
    return SUCCESS;

ERR_FRAME_SIZE:
    fprintf(stderr, "Frame size: %u, %02X - %02X - %02X", *rx_size_ptr, (*rx_size_ptr >> 16) & 0xFF, (*rx_size_ptr >> 8) & 0xFF, *rx_size_ptr & 0xFF);
    return ERR;
}

int main(int argc, char **argv) {
#ifdef PC_TX_FRAME
    int pc_fd = 0;
#endif
    int spi_fd = 0;
    uint8_t rx_data[MAX_JPEG_FRAME_SIZE];
    uint16_t cap_count = 256;
    uint32_t rx_size = 0;

    if (argc > 1) {
        sscanf(argv[1], "%hu", &cap_count);
    }

#ifdef PC_TX_FRAME
    if (pc_open(&pc_fd) < PC_OK) {
        return ERR;
    }
#endif

    if (spi_open(&spi_fd) < SPI_SUCCESS) {
        return ERR;
    }

    for (uint16_t i = 0; i < cap_count; i++) {
        if (SUCCESS == get_frame(spi_fd, rx_data, &rx_size)) {
#ifdef PC_TX_FRAME
            (void)pc_send(pc_fd, rx_data, rx_size);
#endif
#ifdef SAVE_IMAGE
            (void)save_image(rx_data, rx_size);
#endif
        }
    }

#ifdef PC_TX_FRAME
    pc_close(pc_fd);
#endif
    spi_close(spi_fd);
    return SUCCESS;
}