/*
 * nRF Radio Main - Migrated from Raspberry Pi radio_v2
 * 3-stage initialization with ACK tracking
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
#include <nrfx_clock.h>
#endif

#include "../coordinators/coordinators.h"
#include "channel_api.h"
#include "wifi_manager.h"
#include "shared_buffers.h"
#include "message.h"
#include "gpio_handler.h"
#ifdef nRF_STATIC_IMAGE
#include "big_jpeg.h"
#endif

LOG_MODULE_REGISTER(app_main, LOG_LEVEL_INF);

/* External queues */
extern struct k_msgq control_flow_task_queue;
extern struct k_msgq image_flow_task_queue;
extern struct k_msgq spi_channel_queue;
extern struct k_msgq tcp_channel_queue;

/* Main task queue for ACKs */
K_MSGQ_DEFINE(main_task_queue, sizeof(MSG_T), 16, 4);

/* Buffer synchronizer queue for SPI->TCP handoff */
K_MSGQ_DEFINE(buffer_synchronizer, sizeof(MSG_T), 2, 4);

static void send_command(struct k_msgq *queue, uint8_t dest_task, uint8_t cmd, uint8_t param)
{
	MSG_T msg = {0};
	msg.src_task = TASK_MAIN;
	msg.dest_task = dest_task;
	msg.cmd = cmd;
	msg.param = param;
	msg.priority = PRIO_NORMAL;
	msg.ack = 0;
	
	k_msgq_put(queue, &msg, K_NO_WAIT);
}

int main(void)
{
#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
	nrfx_clock_divider_set(NRF_CLOCK_DOMAIN_HFCLK, NRF_CLOCK_HFCLK_DIV_1);
#endif

	/* Early init: Set TX_READY GPIO HIGH immediately to prevent false STM32 interrupts */
	if (spi_tx_ready_gpio_early_init() < 0) {
		LOG_ERR("Failed to initialize TX_READY GPIO");
		return -1;
	}

	LOG_INF("========================================");
	LOG_INF("                nRF Radio               ");
	LOG_INF("========================================");
	LOG_INF("Starting nRF Radio firmware...");
#ifdef nRF_STATIC_IMAGE
	LOG_INF("nRF_STATIC_IMAGE mode enabled - using fixed image data");
#endif

	/* Wait for WPA supplicant initialization */
	k_sleep(K_SECONDS(2));

	/* Initialize WiFi manager */
	wifi_manager_init();
	LOG_INF("WiFi manager initialized");

		/* Bring up WiFi for TCP connectivity */
	LOG_INF("Bringing up WiFi...");
	while (!wifi_manager_is_up()) {
		if (wifi_manager_request_up() < 0) {
			k_sleep(K_SECONDS(4));
			continue;
		}
		k_sleep(K_MSEC(200));
		wait_for_wifi_up(K_FOREVER);
	}
	
	LOG_INF("WiFi connected successfully");
	
	/* Allow network stack to stabilize after WiFi connection */
	LOG_INF("Waiting for network stack to stabilize...");
	k_sleep(K_SECONDS(14));	
	/* Stage 1: Initialize channels - threads start immediately */
	extern int spi_channel_init(void);
	extern int tcp_channel_init(void);
	
	if (spi_channel_init() != 0) {
		LOG_ERR("Failed to initialize SPI channel");
		return -1;
	}
	
	if (tcp_channel_init() != 0) {
		LOG_ERR("Failed to initialize TCP channel");
		return -1;
	}

	/* Initialize coordinators - threads start immediately */
	control_flow_coordinator_init();
	LOG_INF("Control flow coordinator initialized");
	
	image_flow_coordinator_init();
	LOG_INF("Image flow coordinator initialized");
	
	LOG_INF("Stage 1 complete: All threads running and listening");

	/* Stage 2: Send OPEN commands to channels */
	send_command(&spi_channel_queue, TASK_SPI_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);
	send_command(&tcp_channel_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);

	/* Main event loop - 3-stage initialization with ACK tracking */
	bool channels_opened = false;
	bool spi_open_ack = false;
	bool tcp_open_ack = false;
	bool coordinators_started = false;
	bool cfc_start_ack = false;
	bool ifc_start_ack = false;
	bool system_operational = false;

	while (1) {
		MSG_T msg;
#ifdef nRF_STATIC_IMAGE
		/* Use short timeout in nRF_STATIC_IMAGE mode for timer accuracy */
		if (k_msgq_get(&main_task_queue, &msg, K_MSEC(10)) != 0) {
#else
		if (k_msgq_get(&main_task_queue, &msg, K_MSEC(500)) != 0) {
#endif
			/* Timeout - check timer and continue */
			goto check_timer;
		}

		LOG_INF("Main received: src=0x%02X dest=0x%02X cmd=0x%02X param=0x%02X ack=%d",
		        msg.src_task, msg.dest_task, msg.cmd, msg.param, msg.ack);

		if (msg.ack == 0) {
			LOG_WRN("Main: ignoring message with ack=0");
			continue;
		}

		/* Track channel OPEN ACKs */
		if (msg.cmd == CMD_EXEC && msg.param == PARAM_EXEC_OPEN) {
			if (msg.dest_task == TASK_SPI_CHANNEL) {
				spi_open_ack = (msg.ack > 0);
				if (!spi_open_ack) {
					LOG_ERR("SPI channel failed to open");
				}
			} else if (msg.dest_task == TASK_TCP_CHANNEL) {
				tcp_open_ack = (msg.ack > 0);
				if (!tcp_open_ack) {
					LOG_WRN("TCP channel failed to open (will retry)");
				}
			}
		}
		/* Track coordinator START ACKs */
		else if (msg.cmd == CMD_START) {
			if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
				cfc_start_ack = (msg.ack > 0);
				if (!cfc_start_ack) {
					LOG_ERR("Control flow coordinator start failed");
				}
			} else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
				ifc_start_ack = (msg.ack > 0);
				if (!ifc_start_ack) {
					LOG_ERR("Image flow coordinator start failed");
				}
			}
		}

		/* Stage 2→3: Channels opened → Start coordinators */
		if (!coordinators_started && !channels_opened && spi_open_ack && tcp_open_ack) {
			channels_opened = true;
			LOG_INF("Stage 2 complete: Channels opened successfully");
			send_command(&control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_START, PARAM_NONE);
			send_command(&image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_START, PARAM_NONE);
			coordinators_started = true;
		}

check_timer:
		/* System operational when all stages complete */
		if (!system_operational && coordinators_started && cfc_start_ack && ifc_start_ack) {
			system_operational = true;
			LOG_INF("Stage 3 complete: Coordinators started successfully");
			LOG_INF("------ALL SYSTEMS OPERATIONAL!------");
			
#ifdef nRF_STATIC_IMAGE
			/* Start timer for static image benchmark mode */
			LOG_INF("Starting nRF_STATIC_IMAGE timer (25ms period)");
#endif
		}
		
#ifdef nRF_STATIC_IMAGE
		/* Static image benchmark: send IMAGE_READY every 25ms */
		if (system_operational) {
			static uint64_t last_image_time = 0;
			uint64_t now = k_uptime_get();
			
			if (now - last_image_time >= 15) {
				last_image_time = now;
				
				/* Send IMAGE_READY to IFC */
				MSG_T ready_msg = {0};
				ready_msg.src_task = TASK_MAIN;
				ready_msg.dest_task = TASK_IMAGE_FLOW_COORD;
				ready_msg.cmd = CMD_EXEC;
				ready_msg.param = PARAM_EXEC_IMAGE_READY;
				ready_msg.type = TYPE_CONTENT_DELIVERY;
				ready_msg.val1_u32 = FIXED_IMAGE_SIZE;
				ready_msg.priority = PRIO_NORMAL;
				k_msgq_put(&image_flow_task_queue, &ready_msg, K_NO_WAIT);
			}
		}
#endif
	}

	return 0;
}
