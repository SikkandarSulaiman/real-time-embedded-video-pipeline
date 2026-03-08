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

/**
 * Create all threads - channels and coordinators
 * Threads remain idle until INIT/START commands via message queues
 */
static void create_all_threads(void)
{

	/* Create channel threads */
	extern int spi_channel_init(void);
	extern int tcp_channel_init(void);

	if (spi_channel_init() != 0) {
		LOG_ERR("Failed to create SPI channel thread");
		return;
	}

	if (tcp_channel_init() != 0) {
		LOG_ERR("Failed to create TCP channel thread");
		return;
	}

	/* Create coordinator threads */
	control_flow_coordinator_init();
	image_flow_coordinator_init();

	LOG_INF("All threads created");
	LOG_INF("");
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

	/* Wait for WPA supplicant initialization */
	k_sleep(K_SECONDS(2));

	/* Initialize WiFi manager */
	wifi_manager_init();
	LOG_INF("WiFi manager initialized");

	/* Bring up WiFi for TCP connectivity */
	LOG_INF("Bringing up WiFi...");
	while (!wifi_manager_is_up()) {
		int ret = wifi_manager_request_up();
		if (ret < 0 && ret != -EALREADY) {
			LOG_WRN("WiFi request failed: %d", ret);
			k_sleep(K_SECONDS(1));
			continue;
		}

		if (wait_for_wifi_up(K_SECONDS(30)) != 0) {
			LOG_WRN("Waiting for WiFi IP timed out, retrying...");
		}
	}

	LOG_INF("WiFi connected successfully");

	/* Allow network stack to stabilize after WiFi connection */
	LOG_INF("Waiting for network stack to stabilize...");
	k_sleep(K_SECONDS(4));

	/* Create all threads via single function */
	create_all_threads();

	/* Wait for all threads to be created and ready */
	k_sleep(K_MSEC(200));

	LOG_INF("MAIN: Starting 3-stage initialization");

	/* ======================================== */
	/* Stage 1: Send INIT to all threads       */
	/* ======================================== */
	LOG_INF("MAIN: Stage 1 - Sending INIT to all coordinators and channels");

	send_command(&control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_INIT, PARAM_NONE);
	send_command(&image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_INIT, PARAM_NONE);
	send_command(&spi_channel_queue, TASK_SPI_CHANNEL, CMD_INIT, PARAM_NONE);
	send_command(&tcp_channel_queue, TASK_TCP_CHANNEL, CMD_INIT, PARAM_NONE);

	/* Wait for INIT ACKs from all threads */
	bool cfc_init_ack = false;
	bool ifc_init_ack = false;
	bool spi_init_ack = false;
	bool tcp_init_ack = false;
	uint32_t timeout = 0;

	while ((!cfc_init_ack || !ifc_init_ack || !spi_init_ack || !tcp_init_ack) && timeout < 100) {
		MSG_T msg;
		if (k_msgq_get(&main_task_queue, &msg, K_MSEC(100)) == 0) {
			if (msg.cmd == CMD_INIT) {
				if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
					cfc_init_ack = (msg.ack > 0);
					if (cfc_init_ack) {
						LOG_INF("MAIN: CFC initialized");
					}
				} else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
					ifc_init_ack = (msg.ack > 0);
					if (ifc_init_ack) {
						LOG_INF("MAIN: IFC initialized");
					}
				} else if (msg.dest_task == TASK_SPI_CHANNEL) {
					spi_init_ack = (msg.ack > 0);
					if (spi_init_ack) {
						LOG_INF("MAIN: SPI channel initialized");
					} else {
						LOG_ERR("MAIN: SPI channel init failed");
					}
				} else if (msg.dest_task == TASK_TCP_CHANNEL) {
					tcp_init_ack = (msg.ack > 0);
					if (tcp_init_ack) {
						LOG_INF("MAIN: TCP channel initialized");
					}
				}
			}
		}
		timeout++;
	}

	if (timeout >= 100) {
		LOG_ERR("MAIN: Stage 1 timeout - not all threads responded");
	} else {
		LOG_INF("MAIN: Stage 1 complete - All threads initialized");
	}
	LOG_INF("");

	/* Wait before opening channels */
	k_sleep(K_MSEC(200));

	/* ======================================== */
	/* Stage 2: Open channels and wait for ACK */
	/* ======================================== */
	LOG_INF("MAIN: Stage 2 - Opening channels");

	/* Send OPEN to channels */
	send_command(&spi_channel_queue, TASK_SPI_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);
	send_command(&tcp_channel_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);

	/* Wait for channels to open */
	bool spi_open_ack = false;
	bool tcp_open_ack = false;

	while ((!spi_open_ack || !tcp_open_ack)) {
		MSG_T msg;
		if (k_msgq_get(&main_task_queue, &msg, K_MSEC(100)) == 0) {
			if (msg.cmd == CMD_EXEC && msg.param == PARAM_EXEC_OPEN) {
				if (msg.dest_task == TASK_SPI_CHANNEL) {
					spi_open_ack = (msg.ack > 0);
					if (spi_open_ack) {
						LOG_INF("MAIN: SPI channel opened");
					}
				} else if (msg.dest_task == TASK_TCP_CHANNEL) {
					tcp_open_ack = (msg.ack > 0);
					if (tcp_open_ack) {
						LOG_INF("MAIN: TCP channel opened");
					} else {
						LOG_WRN("MAIN: TCP channel open failed (will continue)");
						tcp_open_ack = true;  /* Don't block on TCP failure */
					}
				}
			}
		}
	}

	LOG_INF("MAIN: Stage 2 complete - Channels opened");
	LOG_INF("");

	/* Wait before starting coordinators */
	k_sleep(K_MSEC(200));

	/* ======================================== */
	/* Stage 3: Start coordinators             */
	/* ======================================== */
	LOG_INF("MAIN: Stage 3 - Starting coordinators");

	/* Send START to coordinators */
	send_command(&control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_START, PARAM_NONE);
	send_command(&image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_START, PARAM_NONE);

	/* Wait for START ACKs from coordinators */
	bool cfc_start_ack = false;
	bool ifc_start_ack = false;
	timeout = 0;

	while ((!cfc_start_ack || !ifc_start_ack) && timeout < 100) {
		MSG_T msg;
		if (k_msgq_get(&main_task_queue, &msg, K_MSEC(100)) == 0) {
			if (msg.cmd == CMD_START) {
				if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
					cfc_start_ack = (msg.ack > 0);
					if (cfc_start_ack) {
						LOG_INF("MAIN: CFC started");
					}
				} else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
					ifc_start_ack = (msg.ack > 0);
					if (ifc_start_ack) {
						LOG_INF("MAIN: IFC started");
					}
				}
			}
		}
		timeout++;
	}

	if (timeout >= 100) {
		LOG_ERR("MAIN: Stage 3 timeout - not all coordinators responded");
	} else {
		LOG_INF("MAIN: Stage 3 complete - Coordinators started");
	}
	LOG_INF("");
	LOG_INF("======= All systems operational =======");

	/* Idle loop - drain main task queue for logging */
	while (1) {
		MSG_T msg;
		if (k_msgq_get(&main_task_queue, &msg, K_MSEC(1000)) == 0) {
			LOG_DBG("MAIN: Received msg src=0x%02X dest=0x%02X cmd=0x%02X param=0x%02X ack=%d",
				msg.src_task, msg.dest_task, msg.cmd, msg.param, msg.ack);
		}
	}

	return 0;
}
