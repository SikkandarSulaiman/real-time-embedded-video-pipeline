#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include "coordinators.h"
#include "channel_api.h"
#include "cam.h"
#include "ble_manager.h"
#ifdef CONFIG_APP_USE_STATIC_IMAGE
#include "big_jpeg.h"
#endif

LOG_MODULE_REGISTER(image_flow_coordinator, LOG_LEVEL_INF);

#define BUF_CHUNK_SIZE (4 * 1024U)

static const struct channel *tx_channel;
static const struct channel *rx_channel;
static atomic_t capture_enabled = ATOMIC_INIT(0);

#ifndef CONFIG_APP_USE_STATIC_IMAGE
static app_cam_image_t cam_image;
static uint8_t cam_buf[2][BUF_CHUNK_SIZE];
static uint16_t chunk_len[2];
#else
static const uint8_t *static_img = fixed_image_data;
static const uint32_t static_img_size = FIXED_IMAGE_SIZE;
#endif

static int capture_controller_set_tx_channel(const struct channel *chan)
{
	if (!chan || !(chan->caps & CAP_IMG_TX)) {
		return -EINVAL;
	}
	tx_channel = chan;
	LOG_DBG("capture: tx channel set kind=%d", chan->kind);
	return 0;
}

static int capture_controller_set_rx_channel(const struct channel *chan)
{
	if (!chan || !(chan->caps & CAP_IMG_RX)) {
		return -EINVAL;
	}
	rx_channel = chan;
	LOG_DBG("capture: rx channel set kind=%d", chan->kind);
	return 0;
}

static int capture_controller_enable_capture(bool enable)
{
	atomic_set(&capture_enabled, enable ? 1 : 0);
	return 0;
}

static bool tx_ready(void)
{
	if (!tx_channel) {
		return false;
	}

	switch (tx_channel->kind) {
	case CH_BLE:
		return ble_manager_is_connected();
	case CH_TCP:
		return tcp_channel_is_connected();
	default:
		return true;
	}
}

static void capture_controller_thread(void *, void *, void *)
{
	volatile static int dummy;

#ifdef CONFIG_APP_USE_STATIC_IMAGE
	for (;;) {
		if (!tx_channel || !tx_ready()) {
			k_sleep(K_MSEC(50));
			continue;
		}

		/* BLE: advertise size via IMG_INFO then raw bytes; TCP: 4-byte size prefix, then raw bytes */
		if (tx_channel->kind == CH_BLE) {
			if (ble_manager_send_img_header(static_img_size) < 0) {
				k_sleep(K_MSEC(100));
				continue;
			}
		} else if ((tx_channel->kind == CH_TCP) || (tx_channel->kind == CH_UDP)) {
			tx_channel->ops->send(tx_channel->ctx, (const uint8_t *)&static_img_size, sizeof(static_img_size), CH_PAYLOAD_IMG, 0xFF);
		}

		const uint8_t *p = static_img;
		uint32_t remaining = static_img_size;
		while (remaining > 0) {
			uint16_t chunk = (remaining > BUF_CHUNK_SIZE) ? BUF_CHUNK_SIZE : remaining;
			if (!tx_ready()) {
				break;
			}
			if (tx_channel->ops->send(tx_channel->ctx, p, chunk, CH_PAYLOAD_IMG, 0xFF) < 0) {
				break;
			}
			p += chunk;
			remaining -= chunk;
		}

		k_sleep(K_MSEC(500));
	}
#else
	int ret;

	ret = app_cam_init(&cam_image, cam_buf[0], cam_buf[1], BUF_CHUNK_SIZE);
	if (ret < 0) {
		LOG_ERR("Failed to init camera: %d", ret);
		return;
	}
	cam_image.internals->chunk_len[0] = &chunk_len[0];
	cam_image.internals->chunk_len[1] = &chunk_len[1];

	for (;;) {
		if (tx_channel == NULL) {
			k_sleep(K_MSEC(50));
			continue;
		}

		if (!atomic_get(&capture_enabled) || !tx_ready()) {
			k_sleep(K_MSEC(50));
			continue;
		}

		ret = app_cam_recv_frame_size(&cam_image);
		if (ret < 0) {
			LOG_ERR("Failed to get frame size: %d", ret);
			k_sleep(K_MSEC(10));
			continue;
		}

		/* BLE: advertise size via IMG_INFO; sockets: 4-byte length prefix */
		if (tx_channel->kind == CH_BLE) {
			if (ble_manager_send_img_header(cam_image.frame_size) < 0) {
				k_sleep(K_MSEC(10));
				continue;
			}
		} else {
			uint32_t size_le = cam_image.frame_size;
			tx_channel->ops->send(tx_channel->ctx, (uint8_t *)&size_le, sizeof(size_le), CH_PAYLOAD_IMG, 0xFF);
		}

		while (1) {
			uint16_t chunk_len_local = 0;
			ret = app_cam_recv_next_chunk(&cam_image, &chunk_len_local, NULL);
			if (ret < 0) {
				LOG_ERR("Chunk receive failed: %d", ret);
				break;
			}
			const uint8_t *chunk = cam_image.data;
			/* BLE path sends raw image only (length advertised via IMG_INFO), others keep frame markers */
			tx_channel->ops->send(tx_channel->ctx, chunk, chunk_len_local, CH_PAYLOAD_IMG, 0xFF);
			if (cam_image.xfer_state != CAM_IMG_STATE_PROGRESS) {
				break;
			}
		}

		app_cam_reset_handle(&cam_image);
	}
#endif
}

static int capture_controller_init(void)
{
	/* Auto-enable continuous capture */
	atomic_set(&capture_enabled, 1);
	return 0;
}

const struct image_flow_coordinator_ops image_flow_coordinator = {
	.init = capture_controller_init,
	.set_tx_channel = capture_controller_set_tx_channel,
	.set_rx_channel = capture_controller_set_rx_channel,
	.enable_capture = capture_controller_enable_capture,
};

K_THREAD_DEFINE(image_flow_thread_id, 2048, capture_controller_thread,
		NULL, NULL, NULL,
		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
