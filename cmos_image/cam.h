#ifndef __APP_CAM_H__
#define __APP_CAM_H__

#include <stdint.h>

#define MAX_CAM_IMAGE_BUF_SIZE (128*1024)
#if 0 // QVGA
#define MIN_CAM_IMAGE_FRAME_SIZE (16*1024)
#define MAX_CAM_IMAGE_FRAME_SIZE (64*1024)
#else // VGA
#define MIN_CAM_IMAGE_FRAME_SIZE (64*1024)
#define MAX_CAM_IMAGE_FRAME_SIZE (144*1024)
#endif

#define CAM_IMG_STATE_IDLE 0U
#define CAM_IMG_STATE_PROGRESS 1U
#define CAM_IMG_STATE_COMPLETE 2U

typedef struct {
    uint8_t is_initialized : 1;
    uint8_t is_pp_enabled : 1; // ping-pong buffers enabled
    uint16_t chunk_count : 14;
    uint16_t *chunk_len[2];
    uint8_t *pp_buf[2];
} app_cam_internals_t;

typedef struct {
    uint8_t *data;
    uint8_t xfer_state;
    uint32_t frame_size;
    uint32_t recvd_size;
    uint32_t buffer_size;
    void *protocol;
    app_cam_internals_t *internals;
} app_cam_image_t;

int app_cam_init(app_cam_image_t *cam_img, uint8_t *rx_buf1, uint8_t *rx_buf2, uint32_t buf_capacity);
int app_cam_recv_frame_size(app_cam_image_t *cam_img);
int app_cam_recv_next_chunk(app_cam_image_t *cam_img, uint16_t *chunk_len, void *cb);
int app_cam_recv_full_image(app_cam_image_t *cam_img, void *cb);
void app_cam_reset_handle(app_cam_image_t *cam_img);
void app_cam_deinit(app_cam_image_t *cam_img);

#endif /* __APP_CAM_H__ */
