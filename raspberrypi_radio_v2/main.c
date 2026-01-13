#include "main.h"
#include "coordinators.h"
#include "control_flow_coordinator.h"
#include "image_flow_coordinator.h"
#include "gpio_handler.h"
#include "spi_channel.h"
#include "tcp_channel.h"
#include "log.h"
#include "threading.h"
#include "task_queues.h"
#include "msg_queue.h"
#include "message.h"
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

static void trigger_msg(msg_queue_t dst_queue, uint8_t dest_task, uint8_t cmd, uint8_t param) {
    MSG_T msg = msg_create_internal(TASK_MAIN, dest_task, cmd, param);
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

    /* Stage 1: Initialize coordinators - creates threads immediately */
    if (control_flow_coordinator.init() != 0) {
        LOG_ERROR("Failed to initialize control flow coordinator");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    if (image_flow_coordinator.init() != 0) {
        LOG_ERROR("Failed to initialize image flow coordinator");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    /* Initialize channels - setup and start workers */
    spi_config_t spi_config = SPI_DEFAULT_CONFIG;
    if (spi_channel_init(&spi_config) != 0) {
        LOG_ERROR("Failed to initialize SPI channel");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    /* Initialize GPIO handler AFTER SPI (wiringPi must be initialized first) */
    if (gpio_ctrl_frame_handler_init() != 0) {
        LOG_ERROR("Failed to initialize GPIO handler for control frames");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    if (tcp_channel_init() != 0) {
        LOG_ERROR("Failed to initialize TCP channel");
        task_queues_cleanup();
        return EXIT_FAILURE;
    }
    
    LOG_INFO("Stage 1 complete: All threads running and listening");

    
    /* Send OPEN commands to channels */
    trigger_msg(g_spi_channel_task_queue, TASK_SPI_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);
    trigger_msg(g_tcp_channel_task_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);

    /* Main event loop - 3-stage initialization with ACK tracking */
    bool channels_opened = false;
    bool spi_open_ack = false;
    bool tcp_open_ack = false;
    bool coordinators_started = false;
    bool cfc_start_ack = false;
    bool ifc_start_ack = false;
    
    while (g_app_running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(g_main_task_queue, &msg, &prio, 500);
        if (ret < 0) {
            continue;
        }

        LOG_DEBUG("Main received ACK from task %u, cmd %u, param %u, ack %d",
                  msg.src_task, msg.cmd, msg.param, msg.ack);

        if (msg.ack == 0) {
            LOG_WARN("Main: ignoring unacked message");
            continue;
        }

        /* Track channel OPEN ACKs */
        if (msg.cmd == CMD_EXEC && msg.param == PARAM_EXEC_OPEN) {
            if (msg.dest_task == TASK_SPI_CHANNEL) {
                spi_open_ack = (msg.ack > 0);
                if (!spi_open_ack) {
                    LOG_ERROR("SPI channel failed to open");
                    g_app_running = false;
                }
            } else if (msg.dest_task == TASK_TCP_CHANNEL) {
                tcp_open_ack = (msg.ack > 0);
                if (!tcp_open_ack) {
                    LOG_WARN("TCP channel failed to open (may retry automatically)");
                }
            }
        }
        
        /* Track coordinator START ACKs */
        else if (msg.cmd == CMD_START) {
            if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
                cfc_start_ack = (msg.ack > 0);
                if (!cfc_start_ack) {
                    LOG_ERROR("Control flow coordinator start failed");
                    g_app_running = false;
                }
            } else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
                ifc_start_ack = (msg.ack > 0);
                if (!ifc_start_ack) {
                    LOG_ERROR("Image flow coordinator start failed");
                    g_app_running = false;
                }
            }
        }

        /* Stage 2→3: Channels opened → Start coordinators */
        if (!coordinators_started && !channels_opened && spi_open_ack && tcp_open_ack) {
            channels_opened = true;
            LOG_INFO("Stage 2 complete: Channels opened successfully");
            trigger_msg(g_control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_START, PARAM_NONE);
            trigger_msg(g_image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_START, PARAM_NONE);
            coordinators_started = true;
        }

        /* System operational when all stages complete */
        if (!g_app_initialized && coordinators_started && cfc_start_ack && ifc_start_ack) {
            g_app_initialized = true;
            LOG_INFO("Stage 3 complete: Coordinators started successfully");
            LOG_INFO("------ALL SYSTEMS OPERATIONAL!------");
            LOG_INFO("Press Ctrl+C to shutdown...");
        }
    }
    
    LOG_INFO("Shutting down...");
    
    trigger_msg(g_control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_STOP, PARAM_NONE);
    trigger_msg(g_image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_STOP, PARAM_NONE);
    /* Close channels */
    trigger_msg(g_spi_channel_task_queue, TASK_SPI_CHANNEL, CMD_EXEC, PARAM_EXEC_CLOSE);
    trigger_msg(g_tcp_channel_task_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_CLOSE);
    
    /* Stop channel worker threads */
    channel_spi_stop_workers();
    channel_tcp_stop_workers();
    
    /* Cleanup task queues */
    task_queues_cleanup();
    
    LOG_INFO("Shutdown complete. Goodbye!");
    
    return EXIT_SUCCESS;
}
