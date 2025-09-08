#include <stdbool.h>

#include "cam.h"
#include "spi.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(app_cam, LOG_LEVEL_INF);

// #define GUARD
#define FRAME_SIZE_BYTES 3
#define CHUNK_SIZE_BYTES (4 * 1024)

static inline bool is_initialized(app_cam_image_t *cam_img) {
    app_cam_internals_t *internals = (app_cam_internals_t*)cam_img->internals;

    if ((internals == NULL) || (0U == internals->is_initialized)) {
        LOG_ERR("Cam object is not initialized");
        return false;
    }

    return true;
}

static bool validate_pp_buffers(app_cam_internals_t *internals, uint8_t *pp1_buf, uint8_t *pp2_buf, uint32_t buf_capacity) {
    uint32_t pp1_start = (uint32_t)pp1_buf;
    uint32_t pp1_end = (uint32_t)(pp1_buf + buf_capacity - 1U);
    uint32_t pp2_start = (uint32_t)pp2_buf;
    uint32_t pp2_end = (uint32_t)(pp2_buf + buf_capacity - 1U);
    bool pp2_start_in_pp1_range = ((pp2_start >= pp1_start) && (pp2_start <= pp1_end));
    bool pp2_end_in_pp1_range = ((pp2_end >= pp1_start) && (pp2_end <= pp1_end));
    
    if (pp2_start_in_pp1_range || pp2_end_in_pp1_range) return false;

    internals->is_pp_enabled = 1U;
    internals->pp_buf[0] = pp1_buf;
    internals->pp_buf[1] = pp2_buf;
    internals->chunk_count = 0U;
    internals->chunk_len[0] = 0U;
    internals->chunk_len[1] = 0U;
    return true;
}

int app_cam_init(app_cam_image_t *cam_img, uint8_t *rx_buf1, uint8_t *rx_buf2, uint32_t buf_capacity) {
    int ret;
    app_cam_internals_t *internals;

    cam_img->data = rx_buf1;
    cam_img->frame_size = 0U;
    cam_img->recvd_size = 0U;
    cam_img->xfer_state = CAM_IMG_STATE_IDLE;
    
    if (NULL == rx_buf1) {
        return -EINVAL;
    }

    if (CHUNK_SIZE_BYTES > buf_capacity) {
        LOG_ERR("Insufficient RX buffer size. Expected a minimum of %d bytes", CHUNK_SIZE_BYTES);
        return -EINVAL;
    }
    cam_img->buffer_size = buf_capacity;

    internals = (app_cam_internals_t*)k_malloc(sizeof(app_cam_internals_t));
    memset(internals, 0U, sizeof(app_cam_internals_t));
    if (NULL == internals) {
        LOG_ERR("Failed to allocate memory for app_cam internals");
        return -ENOMEM;
    }
    cam_img->internals = internals;

    if ((NULL != rx_buf2) && (!validate_pp_buffers(internals, rx_buf1, rx_buf2, buf_capacity))) {
        LOG_ERR("Invalid address for double buffer");
        return -EINVAL;
    }

    cam_img->protocol = k_malloc(sizeof(app_spi_master_t));
    if (NULL == cam_img->protocol) {
        k_free(cam_img->internals);
        LOG_ERR("Failed to allocate memory for SPI handle");
        return -ENOMEM;
    }

    ret = app_spi_open((app_spi_master_t*)cam_img->protocol);
    if (ret < 0) {
        k_free(cam_img->protocol);
        LOG_ERR("Failed to init SPI protocol %d", ret);
        return ret;
    }

    internals->is_initialized = true;
    LOG_DBG("Cam module initialized successfully");
    return 0;
}

int app_cam_recv_frame_size(app_cam_image_t *cam_img) {
	volatile int err;
    volatile uint32_t frame_size;
    uint8_t rx_frame_data[FRAME_SIZE_BYTES];

    if (!is_initialized(cam_img)) {
        return -EPERM;
    }

    err = app_spi_read((app_spi_master_t*)cam_img->protocol, rx_frame_data, FRAME_SIZE_BYTES, NULL);
    if (err < 0) {
        LOG_ERR("SPI frame size error: %d", err);
        return err;
	} else {
		LOG_INF("SPI RX: %02X, %02X, %02X", rx_frame_data[0], rx_frame_data[1], rx_frame_data[2]);
    }

    frame_size = (rx_frame_data[0] << 16) | (rx_frame_data[1] << 8) | rx_frame_data[2];
    LOG_INF("Frame size: %d bytes", frame_size);

    if ((frame_size < MIN_CAM_IMAGE_FRAME_SIZE) || (frame_size > MAX_CAM_IMAGE_FRAME_SIZE)) {
        LOG_ERR("Frame size out of range %d", frame_size);
        return -EINVAL;
    }

    cam_img->frame_size = frame_size;
    cam_img->data = ((app_cam_internals_t*)cam_img->internals)->pp_buf[0];

    return 0;
}

int app_cam_recv_next_chunk(app_cam_image_t *cam_img, uint16_t *chunk_len, void *cb) {
	int err;
    uint8_t *chunk;
    uint8_t chunk_index;
    uint32_t txn_len;
    app_cam_internals_t *internals;

    if (!is_initialized(cam_img)) {
        return -EPERM;
    }

    internals = cam_img->internals;
    txn_len = ((cam_img->frame_size - cam_img->recvd_size) > CHUNK_SIZE_BYTES) ? CHUNK_SIZE_BYTES : (cam_img->frame_size - cam_img->recvd_size);

    if (internals->is_pp_enabled) {
        chunk_index = (internals->chunk_count) & 1;
        chunk = internals->pp_buf[chunk_index];
        *(internals->chunk_len[chunk_index]) = txn_len;
    } else {
        chunk = cam_img->data + cam_img->recvd_size;
    }

#ifdef GUARD
    if (internals->chunk_count == 0) {
        chunk[0] = 0xFF;
        chunk[1] = 0xAA;
        chunk += 2;
    }
#endif

    err = app_spi_read((app_spi_master_t*)cam_img->protocol, chunk, txn_len, cb);
    if (err < 0) {
        LOG_ERR("SPI chunk receive error: %d", err);
        return err;
    }

    if (internals->is_pp_enabled) {
        cam_img->data = chunk;
    }

    internals->chunk_count++;
    cam_img->recvd_size += txn_len;
    cam_img->xfer_state = (cam_img->recvd_size < cam_img->frame_size) ? CAM_IMG_STATE_PROGRESS : CAM_IMG_STATE_COMPLETE;
#ifdef GUARD
    if (cam_img->xfer_state != CAM_IMG_STATE_PROGRESS) {
        chunk[txn_len] = 0xFF;
        chunk[txn_len + 1] = 0xBB;
    }
#endif
    LOG_DBG("Received %d bytes, total received: %d, remaining: %d", txn_len, cam_img->recvd_size, cam_img->frame_size - cam_img->recvd_size);
    if (chunk_len) *chunk_len = txn_len;

    return 0;
}

int app_cam_recv_full_image(app_cam_image_t *cam_img, void *cb) {
	int err;

    if (!is_initialized(cam_img)) {
        return -EPERM;
    }

    app_cam_reset_handle(cam_img);

    err = app_cam_recv_frame_size(cam_img);
    if (err < 0) {
        return err;
    }

    do {
        err = app_cam_recv_next_chunk(cam_img, NULL, cb);
        if (err < 0) {
            return err;
        }
    } while (CAM_IMG_STATE_PROGRESS == cam_img->xfer_state);

    return 0;
}

void app_cam_reset_handle(app_cam_image_t *cam_img) {
    if (is_initialized(cam_img)) {
        cam_img->xfer_state = CAM_IMG_STATE_IDLE;
        cam_img->frame_size = 0U;
        cam_img->recvd_size = 0U;
        ((app_cam_internals_t*)cam_img->internals)->chunk_count = 0;
    }
}

void app_cam_deinit(app_cam_image_t *cam_img) {
    app_cam_internals_t *internals;

    if (NULL == cam_img) {
        return;
    }

    if (cam_img->protocol) {
        app_spi_close((app_spi_master_t*)cam_img->protocol);
    }

    app_cam_reset_handle(cam_img);

    internals = (app_cam_internals_t*)(cam_img->internals);
    if (internals) {
        internals->is_initialized = false;
        k_free(internals);
    }
}
