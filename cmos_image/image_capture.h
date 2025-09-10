#ifndef __IMAGE_CAPTURE_H__
#define __IMAGE_CAPTURE_H__

#include <stdint.h>
#include <zephyr/kernel.h>

typedef enum {
    IMG_TX_CMD_HEADER = 0,
    IMG_TX_CMD_DATA,
    IMG_TX_CMD_FOOTER,
} img_tx_cmdtype_t;

typedef struct {
    img_tx_cmdtype_t cmdtype;
    union {
        uint8_t *data;
        uint32_t frame_size;
    };
    uint8_t chunk_num;
    uint16_t len;
    struct k_sem *tx_complete_sem;
} img_tx_command_t;

int start_image_transfer(void);
int register_img_tx_client(struct k_msgq *client_msgq);
int remove_img_tx_client(struct k_msgq *client_msgq);

#endif
