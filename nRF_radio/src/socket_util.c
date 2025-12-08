/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(socket_util, CONFIG_LOG_DEFAULT_LEVEL);

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/types.h>
#include <zephyr/net/socket.h>
/* Macro called upon a fatal error, reboots the device. */
#include <zephyr/sys/reboot.h>
#include <dk_buttons_and_leds.h>
#include <zephyr/logging/log_ctrl.h>
#include "socket_util.h"

#define FATAL_ERROR()                              \
	LOG_ERR("Fatal error! Rebooting the device."); \
	LOG_PANIC();                                   \
	IF_ENABLED(CONFIG_REBOOT, (sys_reboot(0)))

/* size of stack area used by each thread */
#define STACKSIZE 8192
/* scheduling priority used by each thread */
#define PRIORITY 3
/* Same as COMMAND_MAX_SIZE*/
#define BUFFER_MAX_SIZE 6

// PC server configuration (receiver_v2)
#define PC_SERVER_IP "192.168.127.1"  // Change to your PC's IP address
#define PC_SERVER_PORT 65432          // receiver_v2 server port


/**********External Resources START**************/
extern int wifi_softap_mode_ready(void);
extern int wifi_station_mode_ready(void);
/**********External Resources END**************/

int udp_socket;
int tcp_client_socket;
struct sockaddr_in pc_server_addr;  // PC server address (receiver_v2)
bool socket_connected=false;
char pc_addr_str[32];
socklen_t pc_addr_len=sizeof(pc_server_addr);

// Throughput tracking variables
static uint32_t total_bytes_sent = 0;
static int last_print_time = 0;

/* Define the semaphore wifi_net_ready */
struct k_sem wifi_net_ready;
enum wifi_modes wifi_mode= WIFI_STATION_MODE;

uint8_t socket_recv_buf[BUFFER_MAX_SIZE];
K_MSGQ_DEFINE(socket_recv_queue, sizeof(socket_recv_buf), 1, 4);

static net_util_socket_rx_callback_t socket_rx_cb = 0; 

void net_util_set_callback(net_util_socket_rx_callback_t socket_rx_callback)
{
	socket_rx_cb = socket_rx_callback;
	// If any messages are waiting in the queue, forward them immediately
	uint8_t buf[6];
	while (k_msgq_get(&socket_recv_queue, buf, K_NO_WAIT) == 0) {
		socket_rx_cb(buf, 6);
		LOG_HEXDUMP_INF(buf, 6, "socket_rx_cb");
	}
}

uint8_t process_socket_rx_buffer(char *socket_rx_buf, char *command_buf)
{
	uint8_t command_length = 0;

	// Check if socket_rx_buf contains start code (0x55)
	if (socket_rx_buf[0] == 0x55)
	{
		// Find the end code (0xAA) and extract the command
		for (uint8_t i = 1; i < CAM_COMMAND_MAX_SIZE; i++)
		{
			if (socket_rx_buf[i] == 0xAA)
			{
				// Copy the command to command_buf
				for (uint8_t j = 1; j < i; j++)
				{
					command_buf[j - 1] = socket_rx_buf[j];
				}
				command_length = i - 1; // Length of the command
				break;
			}
		}
	}
	return command_length;
}

static void trigger_socket_rx_callback_if_set()
{
	if (socket_rx_cb != 0) {
		socket_rx_cb(socket_recv_buf, 6);
	} else {
		k_msgq_put(&socket_recv_queue, &socket_recv_buf, K_NO_WAIT);
	}
}

static void button_handler(uint32_t button_state, uint32_t has_changed)
{
	uint32_t buttons = button_state & has_changed;
	if (buttons & DK_BTN1_MSK) {
		wifi_mode = WIFI_SOFTAP_MODE;
	}else if (buttons & DK_BTN2_MSK){
		#if defined(CONFIG_SAMPLE_SCOKET_TCP)
			close(tcp_client_socket);
		#else
			close(udp_socket);
		#endif
		socket_connected = false;
	}
}

uint32_t cam_send(const void *buf, size_t len){
	uint32_t sent_len = 0;
	
	total_bytes_sent += len;
	int now = k_uptime_get() / 1000;
	if (now != last_print_time) {
		LOG_INF("Throughput: %.02f kbps", total_bytes_sent * 8 / 1000.0F);
		total_bytes_sent = 0;
		last_print_time = now;
	}
		#if defined(CONFIG_SAMPLE_SCOKET_TCP)
			if (send(tcp_client_socket, buf, len, 0) == -1) {
				LOG_ERR("TCP send failed: %d", -errno);
				close(tcp_client_socket);
				socket_connected = false;
				return 0;
			}
			sent_len = len;
		#else
		for (uint8_t i = 0; i < (len/1024); i++) {
			sent_len += sendto(udp_socket, (uint8_t *)buf + (i * 1024), 1024, 0, (struct sockaddr *)&pc_server_addr, sizeof(pc_server_addr));
		}
		if (len % 1024) {
			sent_len += sendto(udp_socket, (uint8_t *)buf + (len - (len % 1024)), len % 1024, 0, (struct sockaddr *)&pc_server_addr, sizeof(pc_server_addr));
		}
		#endif
		return sent_len;
}

/* Thread to setup WiFi, Network, Sockets step by step */
static void wifi_net_sockets(void)
{
	int ret;
	ssize_t bytes_recived;

	k_sem_init(&wifi_net_ready, 0, 1);

	if (dk_leds_init() != 0)
	{
		LOG_ERR("Failed to initialize the LED library");
	}
	if (dk_buttons_init(button_handler)!= 0)
	{
		LOG_ERR("Failed to initialize the LED library");
	}
	LOG_INF("\r\n\r\nPress Button1 in THREE seconds to change WiFi from Station mode to softAP mode.\r\n");
	k_sleep(K_SECONDS(1));

    if(wifi_mode == WIFI_SOFTAP_MODE){
		ret = wifi_softap_mode_ready();
	}else{
		ret = wifi_station_mode_ready();
	}

	if (ret < 0)
	{
		LOG_ERR("wifi network connection is not ready, error: %d", -errno);
		FATAL_ERROR();
		return;
	}

	// Configure PC server address (receiver_v2)
	pc_server_addr.sin_family = AF_INET;
	pc_server_addr.sin_port = htons(PC_SERVER_PORT);
	ret = zsock_inet_pton(AF_INET, PC_SERVER_IP, &pc_server_addr.sin_addr);
	if (ret != 1)
	{
		LOG_ERR("Invalid PC server IP address");
		FATAL_ERROR();
		return;
	}

	#if defined(CONFIG_SAMPLE_SCOKET_TCP)
		// TCP Client Mode - Connect to PC server
		tcp_client_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		
		if (tcp_client_socket < 0)
		{
			LOG_ERR("Failed to create TCP socket: %d", -errno);
			FATAL_ERROR();
			return;
		}
		
		LOG_INF("Connecting to PC server %s:%d...", PC_SERVER_IP, PC_SERVER_PORT);
		ret = connect(tcp_client_socket, (struct sockaddr *)&pc_server_addr, sizeof(pc_server_addr));
		if (ret < 0)
		{
			LOG_ERR("TCP connect failed: %d", -errno);
			close(tcp_client_socket);
			FATAL_ERROR();
			return;
		}
		
		LOG_INF("Connected to PC server %s:%d", PC_SERVER_IP, PC_SERVER_PORT);
		socket_connected = true;
		
		// Receive commands from PC server
		while((bytes_recived = recv(tcp_client_socket, socket_recv_buf, sizeof(socket_recv_buf), 0)) > 0){
			trigger_socket_rx_callback_if_set(socket_recv_buf);
		}
		
		if (bytes_recived == -1) {
			LOG_ERR("Receiving failed: %d", -errno);
		} else if (bytes_recived == 0) {
			LOG_INF("Server disconnected");
		}
		
		close(tcp_client_socket);
		socket_connected = false;
	#else
		// UDP Client Mode - Send to PC server
		udp_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (udp_socket < 0)
		{
			LOG_ERR("Failed to create UDP socket: %d", -errno);
			FATAL_ERROR();
			return;
		}
		
		LOG_INF("UDP client ready to send to PC server %s:%d", PC_SERVER_IP, PC_SERVER_PORT);
		socket_connected = true;
		
		// Receive commands from PC server (if any)
		struct timeval timeout;
		timeout.tv_sec = 0;
		timeout.tv_usec = 100000; // 100ms timeout
		setsockopt(udp_socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
		
		while(socket_connected){
			bytes_recived = recvfrom(udp_socket, socket_recv_buf, sizeof(socket_recv_buf), 0, NULL, NULL);
			if(bytes_recived > 0){
				trigger_socket_rx_callback_if_set(socket_recv_buf);
			}
			// Timeout is normal for UDP client, continue sending
		}

		close(udp_socket);
		socket_connected = false;

	#endif
}

K_THREAD_DEFINE(wifi_net_sockets_id, STACKSIZE, wifi_net_sockets, NULL, NULL, NULL,
				PRIORITY, 0, 0);