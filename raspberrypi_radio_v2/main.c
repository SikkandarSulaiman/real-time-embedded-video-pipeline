#include "main.h"
#include "coordinators/coordinators.h"
#include "coordinators/control_flow/control_flow_coordinator.h"
#include "coordinators/image_flow/image_flow_coordinator.h"
#include "channels/spi_channel.h"
#include "channels/tcp_channel.h"
#include "utils/log.h"
#include "utils/threading.h"
#include "utils/task_queues.h"
#include "utils/msg_queue.h"
#include "common/message/message.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>

/* Configuration Macros */
#define LOG_LEVEL               LOG_LEVEL_INFO

/* Global application state */
volatile bool g_app_running = true;
volatile bool g_app_initialized = false;

static void trigger_msg(msg_queue_t dst_queue, uint32_t msg_id) {
    MSG_T msg = {0};
    msg_init(&msg);
    msg.priority = PRIO_NORMAL;
    msg.msg_id = msg_id;
    msg_queue_put(dst_queue, &msg, msg.priority, 1000);
}

/* Signal handler for graceful shutdown */
void signal_handler(int signum) {
    LOG_INFO("Received signal %d", signum);
    
    if (!g_app_initialized) {
        /* During initialization, exit immediately */
        LOG_WARN("Signal received during initialization, exiting immediately");
        exit(EXIT_FAILURE);
    }
    
    /* Otherwise, signal graceful shutdown */
    g_app_running = false;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    
    printf("========================================\n");
    printf("  Raspberry Pi Radio v2\n");
    printf("  Video Transfer System\n");
    printf("========================================\n\n");
    
    /* Set log level from macro */
    log_set_level(LOG_LEVEL);
    
    /* Setup signal handlers */
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    LOG_INFO("Starting Raspberry Pi Radio v2...");
    
    /* Initialize task message queues */
    if (task_queues_init() != 0) {
        LOG_ERROR("Failed to initialize task queues");
        return EXIT_FAILURE;
    }
    
    /* Setup SPI channel (input) with defaults */
    spi_config_t spi_config = SPI_DEFAULT_CONFIG;
    
    if (spi_channel_setup(&spi_config) != 0) {
        LOG_ERROR("Failed to setup SPI channel");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    /* Start SPI channel worker threads (waits on message queue) */
    if (channel_spi_start_workers() != 0) {
        LOG_ERROR("Failed to start SPI channel workers");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    /* Setup TCP channel (output) with defaults */
    if (tcp_channel_setup() != 0) {
        LOG_ERROR("Failed to setup TCP channel");
        channel_spi_stop_workers();
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    /* Start TCP channel worker threads (waits on message queue) */
    if (channel_tcp_start_workers() != 0) {
        LOG_ERROR("Failed to start TCP channel workers");
        channel_spi_stop_workers();
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    /* Kick off configuration via message queues (non-blocking) */
    /* Open channels so we can start streaming once ready */
    trigger_msg(g_spi_channel_task_queue, MSG_RADIO_MAIN_SPI_OPEN);
    trigger_msg(g_tcp_channel_task_queue, MSG_RADIO_MAIN_TCP_OPEN);
    
    sleep(1); /* brief pause for threads to execute action */

    /* Main event loop */
    bool cfc_thread_started = false;
    bool ifc_thread_started = false;
    bool cfc_init_ack = false;
    bool ifc_init_ack = false;
    bool cfc_start_ack = false;
    bool ifc_start_ack = false;
    bool spi_open_ack = false;
    bool tcp_open_ack = false;
    bool init_msgs_sent = false;
    bool start_msgs_sent = false;
    
    while (g_app_running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(g_main_task_queue, &msg, &prio, 500);
        if (ret < 0) {
            continue;
        }

        if (msg.ack == 0) {
            /* Should not see unacked msgs here */
            continue;
        }

        switch (msg.msg_id) {
            case MSG_RADIO_MAIN_CFC_INIT:
                if (msg.ack > 0) cfc_init_ack = true;
                else {
                    LOG_ERROR("Control flow coordinator initialization failed");
                    g_app_running = false;
                }
                break;
            case MSG_RADIO_MAIN_IFC_INIT:
                if (msg.ack > 0) ifc_init_ack = true;
                else {
                    LOG_ERROR("Image flow coordinator initialization failed");
                    g_app_running = false;
                }
                break;
            case MSG_RADIO_MAIN_CFC_START:
                if (msg.ack > 0) cfc_start_ack = true;
                else {
                    LOG_ERROR("Control flow coordinator start failed");
                    g_app_running = false;
                }
                break;
            case MSG_RADIO_MAIN_IFC_START:
                if (msg.ack > 0) ifc_start_ack = true;
                else {
                    LOG_ERROR("Image flow coordinator start failed");
                    g_app_running = false;
                }
                break;
            case MSG_RADIO_MAIN_SPI_OPEN:
                if (msg.ack > 0) spi_open_ack = true;
                else {
                    LOG_ERROR("SPI channel failed to open");
                    g_app_running = false;
                }
                break;
            case MSG_RADIO_MAIN_TCP_OPEN:
                if (msg.ack > 0) tcp_open_ack = true;
                else {
                    LOG_ERROR("TCP channel failed to open and connect. Retrying...");
                    trigger_msg(g_tcp_channel_task_queue, MSG_RADIO_MAIN_TCP_OPEN);
                }
                break;
            default:
                break;
        }

        if (spi_open_ack && tcp_open_ack && !cfc_thread_started && !ifc_thread_started) {
            LOG_INFO("Starting control/image flow coordinator threads...");
            if (control_flow_coordinator.start && control_flow_coordinator.start() != 0) {
                LOG_ERROR("Failed to start control flow coordinator");
                g_app_running = false;
                continue;
            }
            if (image_flow_coordinator.start() != 0) {
                LOG_ERROR("Failed to start image flow coordinator");
                g_app_running = false;
                continue;
            }
            cfc_thread_started = true;
            ifc_thread_started = true;
        }

        if (cfc_thread_started && ifc_thread_started && !init_msgs_sent) {
            trigger_msg(g_control_flow_task_queue, MSG_RADIO_MAIN_CFC_INIT);
            trigger_msg(g_image_flow_task_queue, MSG_RADIO_MAIN_IFC_INIT);
            init_msgs_sent = true;
        }

        if (init_msgs_sent && cfc_init_ack && ifc_init_ack && !start_msgs_sent) {
            trigger_msg(g_control_flow_task_queue, MSG_RADIO_MAIN_CFC_START);
            trigger_msg(g_image_flow_task_queue, MSG_RADIO_MAIN_IFC_START);
            start_msgs_sent = true;
        }

        if (!g_app_initialized && cfc_start_ack && ifc_start_ack && spi_open_ack && tcp_open_ack) {
            g_app_initialized = true;
            LOG_INFO("All systems operational!");
             LOG_INFO("Press Ctrl+C to shutdown...");
        }
    }
    
    LOG_INFO("Shutting down...");
    
    trigger_msg(g_control_flow_task_queue, MSG_RADIO_MAIN_CFC_STOP);
    trigger_msg(g_image_flow_task_queue, MSG_RADIO_MAIN_IFC_STOP);
    /* Close channels */
    trigger_msg(g_spi_channel_task_queue, MSG_RADIO_MAIN_SPI_CLOSE);
    trigger_msg(g_tcp_channel_task_queue, MSG_RADIO_MAIN_TCP_CLOSE);
    image_flow_coordinator.stop();
    if (control_flow_coordinator.stop) control_flow_coordinator.stop();
    
    /* Stop channel worker threads */
    channel_spi_stop_workers();
    channel_tcp_stop_workers();
    
    /* Cleanup task queues */
    task_queues_cleanup();
    
    LOG_INFO("Shutdown complete. Goodbye!");
    
    return EXIT_SUCCESS;
}
