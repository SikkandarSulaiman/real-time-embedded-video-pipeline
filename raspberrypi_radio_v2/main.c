#include "main.h"
#include "coordinators.h"
#include "control_flow_coordinator.h"
#include "image_flow_coordinator.h"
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
#define LOG_LEVEL               LOG_LEVEL_DEBUG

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
    LOG_DEBUG("Main: triggering SPI open message");
    trigger_msg(g_spi_channel_task_queue, TASK_SPI_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);
    trigger_msg(g_tcp_channel_task_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);
    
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

        LOG_DEBUG("Main received message:");

        if (msg.ack == 0) {
            /* Should not see unacked msgs here */
            LOG_WARN("Main: ignoring unacked message");
            continue;
        }

        /* Route by cmd/param instead of full msg_id */
        if (msg.cmd == CMD_INIT) {
            if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
                if (msg.ack > 0) cfc_init_ack = true;
                else {
                    LOG_ERROR("Control flow coordinator initialization failed");
                    g_app_running = false;
                }
            } else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
                if (msg.ack > 0) ifc_init_ack = true;
                else {
                    LOG_ERROR("Image flow coordinator initialization failed");
                    g_app_running = false;
                }
            }
        } else if (msg.cmd == CMD_START) {
            if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
                if (msg.ack > 0) cfc_start_ack = true;
                else {
                    LOG_ERROR("Control flow coordinator start failed");
                    g_app_running = false;
                }
            } else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
                if (msg.ack > 0) ifc_start_ack = true;
                else {
                    LOG_ERROR("Image flow coordinator start failed");
                    g_app_running = false;
                }
            }
        } else if (msg.cmd == CMD_EXEC) {
            if (msg.param == PARAM_EXEC_OPEN) {
                if (msg.dest_task == TASK_SPI_CHANNEL) {
                    if (msg.ack > 0) spi_open_ack = true;
                    else {
                        LOG_ERROR("SPI channel failed to open");
                        g_app_running = false;
                    }
                } else if (msg.dest_task == TASK_TCP_CHANNEL) {
                    if (msg.ack > 0) tcp_open_ack = true;
                    else {
                        LOG_ERROR("TCP channel failed to open and connect. Retrying...");
                        trigger_msg(g_tcp_channel_task_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_OPEN);
                    }
                }
            }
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
            trigger_msg(g_control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_INIT, PARAM_NONE);
            trigger_msg(g_image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_INIT, PARAM_NONE);
            init_msgs_sent = true;
        }

        if (init_msgs_sent && cfc_init_ack && ifc_init_ack && !start_msgs_sent) {
            trigger_msg(g_control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_START, PARAM_NONE);
            trigger_msg(g_image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_START, PARAM_NONE);
            start_msgs_sent = true;
        }

        if (!g_app_initialized && cfc_start_ack && ifc_start_ack && spi_open_ack && tcp_open_ack) {
            g_app_initialized = true;
            LOG_INFO("All systems operational!");
             LOG_INFO("Press Ctrl+C to shutdown...");
        }
    }
    
    LOG_INFO("Shutting down...");
    
    trigger_msg(g_control_flow_task_queue, TASK_CONTROL_FLOW_COORD, CMD_STOP, PARAM_NONE);
    trigger_msg(g_image_flow_task_queue, TASK_IMAGE_FLOW_COORD, CMD_STOP, PARAM_NONE);
    /* Close channels */
    trigger_msg(g_spi_channel_task_queue, TASK_SPI_CHANNEL, CMD_EXEC, PARAM_EXEC_CLOSE);
    trigger_msg(g_tcp_channel_task_queue, TASK_TCP_CHANNEL, CMD_EXEC, PARAM_EXEC_CLOSE);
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
