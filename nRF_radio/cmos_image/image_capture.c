#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(image_thread, LOG_LEVEL_INF);

#include "image_capture.h"
#include "cam.h"

#define BUF_CHUNK_SIZE 4*1024U
#define MAX_IMG_TX_CLIENTS 3
#define MAX_SEM_COUNT_PER_CLIENT 3
#define PUT_CMD_SELF(cmd) do { \
    singleton_msg.command = cmd; \
    singleton_msg.tx_client_msgq = NULL; \
    if (k_msgq_put(&img_thread_cmds, &singleton_msg, K_NO_WAIT) != 0) { \
        LOG_ERR("Failed to put command in message queue"); \
    } \
} while (0)
#define PUT_CMD_SELF_TX_ARG(cmd, client_msgq) do {  \
    singleton_msg.command = cmd; \
    singleton_msg.tx_client_msgq = client_msgq; \
    if (k_msgq_put(&img_thread_cmds, &singleton_msg, K_NO_WAIT) != 0) { \
        LOG_ERR("Failed to put command in message queue"); \
    } \
} while (0)

typedef enum {
    CAM_INIT_DOUBLE_BUFFER = 0,
    CAM_INIT_SINGLE_BUFFER,
    CAM_START_NEW_IMAGE,
    CAM_START_NEXT_CHUNK,
    CAM_RESET_IMAGE,
    CAM_GET_FULL_IMAGE,
    CAM_REGISTER_TX_CLIENT,
    CAM_REMOVE_TX_CLIENT,
    CAM_WAIT_FOR_TX_COMPLETE,
    CAM_DEINIT
} app_cam_command_t;

typedef struct {
    app_cam_command_t command;
    struct k_msgq *tx_client_msgq;
} img_thread_msg_t;

typedef struct {
    struct k_msgq *tx_client_msgq;
    uint8_t failure_count;
    struct k_sem img_tx_complete_sem;
} img_tx_client_t;

typedef struct {
    uint8_t buf[BUF_CHUNK_SIZE];
    uint16_t len;
} app_cam_image_data_t;

app_cam_image_data_t cam_img_data[2];
uint8_t thread_error = 0U;
uint8_t num_tx_clients = 0U;
uint8_t stop_capture_flag = 0U;
uint8_t remove_tx_client_flag = 0U;
app_cam_image_t h_cam_image;
img_thread_msg_t singleton_msg;
img_tx_command_t singleton_tx_cmd;
K_MSGQ_DEFINE(img_thread_cmds, sizeof(img_thread_msg_t), 8, 4);
img_tx_client_t tx_clients[MAX_IMG_TX_CLIENTS];

int start_image_transfer(void) {
    stop_capture_flag = 0U;
    PUT_CMD_SELF(CAM_INIT_DOUBLE_BUFFER);
    return 0;
}

int register_img_tx_client(struct k_msgq *client_msgq) {
    if (num_tx_clients < MAX_IMG_TX_CLIENTS) {
        for (uint8_t i = 0; i < num_tx_clients; i++) {
            if (tx_clients[i].tx_client_msgq == client_msgq) {
                LOG_ERR("Client already registered");
                return -EEXIST;
            }
        }
        PUT_CMD_SELF_TX_ARG(CAM_REGISTER_TX_CLIENT, client_msgq);
    } else {
        LOG_ERR("Max image TX clients reached");
        return -ENOMEM;
    }

    return 0;
}

int remove_img_tx_client(struct k_msgq *client_msgq) {
    if (num_tx_clients > 0) {
        for (uint8_t i = 0; i < num_tx_clients; i++) {
            if (tx_clients[i].tx_client_msgq == client_msgq) {
                PUT_CMD_SELF(CAM_REMOVE_TX_CLIENT);
                return 0;
            }
        }
        LOG_ERR("Client not found");
        return -ENOENT;
    } else {
        LOG_ERR("No image TX clients to remove");
        return -ENODEV;
    }

    return 0;
}

static int send_image_data_to_tx_client(uint16_t chunk_count) {    
    int status = 0;
    uint8_t buf_index = chunk_count & 1;
    if (num_tx_clients > 0) {
        singleton_tx_cmd.chunk_num = chunk_count;
        singleton_tx_cmd.cmdtype = IMG_TX_CMD_DATA;
        singleton_tx_cmd.data = cam_img_data[buf_index].buf;
        singleton_tx_cmd.len = cam_img_data[buf_index].len;
        for (uint8_t i = 0; i < num_tx_clients; i++) {
            singleton_tx_cmd.tx_complete_sem = &tx_clients[i].img_tx_complete_sem;
            status = k_msgq_put(tx_clients[i].tx_client_msgq, &singleton_tx_cmd, K_NO_WAIT);
        }
    }
    return status;
}

extern const struct gpio_dt_spec p02;

static void img_capture_main(void) {
    int ret;
    int putq_status;
    uint8_t header_sent = 0U;
    img_thread_msg_t read_msg;
    static uint64_t last_time = 0U;
    volatile uint32_t frame_count = 0U;
    double cap_fps = 0.0F;

    k_sleep(K_SECONDS(1));

#if 1
    while(1) {
        uint64_t now = k_uptime_get();
        uint64_t ticks = now - last_time;
        if (ticks >= 1000) {
            cap_fps = frame_count / (ticks / 1000.0F);
            LOG_INF("Image transfer FPS: %.02f", cap_fps);
            frame_count = 0U;
            last_time = now;
        }

        k_msgq_get(&img_thread_cmds, &read_msg, K_FOREVER);
        switch (read_msg.command) {
            case CAM_INIT_DOUBLE_BUFFER:
                ret = app_cam_init(&h_cam_image, cam_img_data[0].buf, cam_img_data[1].buf, BUF_CHUNK_SIZE);
                if (ret < 0) {
                    LOG_ERR("Failed to initialize camera with double buffer");
                } else {
                    PUT_CMD_SELF(CAM_START_NEW_IMAGE);
                }
                h_cam_image.internals->chunk_len[0] = (uint16_t *)&cam_img_data[0].len;
                h_cam_image.internals->chunk_len[1] = (uint16_t *)&cam_img_data[1].len;
                LOG_DBG("Camera initialized with double buffer");
                break;

            case CAM_INIT_SINGLE_BUFFER:
                /* raise not implemented error */
                LOG_ERR("Single buffer mode not implemented");
                break;

            case CAM_START_NEW_IMAGE:
                k_sleep(K_SECONDS(1));
                gpio_pin_toggle_dt(&p02);
                ret = app_cam_recv_frame_size(&h_cam_image);
                gpio_pin_toggle_dt(&p02);
                if (ret < 0) {
                    LOG_ERR("Failed to get frame size: %d", ret);
                    PUT_CMD_SELF(CAM_START_NEW_IMAGE);
                    break;
                }
                if (num_tx_clients > 0) {
                    singleton_tx_cmd.cmdtype = IMG_TX_CMD_HEADER;
                    singleton_tx_cmd.frame_size = h_cam_image.frame_size;
                    for (uint8_t i = 0; i < num_tx_clients; i++) {
                        singleton_tx_cmd.tx_complete_sem = &tx_clients[i].img_tx_complete_sem;
                        putq_status = k_msgq_put(tx_clients[i].tx_client_msgq, &singleton_tx_cmd, K_NO_WAIT);
                        if (putq_status != 0) {
                            LOG_ERR("Failed to send header command to TX client %d: %d", i, putq_status);
                        }
                    }
                    PUT_CMD_SELF(CAM_WAIT_FOR_TX_COMPLETE);
                    header_sent = 1U;
                }
                PUT_CMD_SELF(CAM_START_NEXT_CHUNK);
                LOG_DBG("New image started, expected frame size: %d bytes", h_cam_image.frame_size);
                break;

            case CAM_START_NEXT_CHUNK:
                uint16_t chunk_count = h_cam_image.internals->chunk_count;
                if (header_sent && (chunk_count > 0)) {
                    putq_status = send_image_data_to_tx_client(chunk_count-1);
                    if (putq_status != 0) {
                        LOG_ERR("Failed to send image chunk %d to TX clients: %d", chunk_count-1, putq_status);
                    }
                    PUT_CMD_SELF(CAM_WAIT_FOR_TX_COMPLETE);
                }
                gpio_pin_toggle_dt(&p02);
                app_cam_recv_next_chunk(&h_cam_image, NULL, NULL);
                gpio_pin_toggle_dt(&p02);
                LOG_DBG("Rxd chunk: %d, size: %d bytes", chunk_count, cam_img_data[(chunk_count) & 1].len);
                if (h_cam_image.xfer_state != CAM_IMG_STATE_PROGRESS) {
                    LOG_DBG("Image transfer complete, total chunks: %d", chunk_count);
                    if (header_sent) {
                        putq_status = send_image_data_to_tx_client(chunk_count);
                        if (putq_status != 0) {
                            LOG_ERR("Failed to send image chunk %d to TX clients: %d", chunk_count, putq_status);
                        }
                        PUT_CMD_SELF(CAM_WAIT_FOR_TX_COMPLETE);
                    }
                    PUT_CMD_SELF(CAM_RESET_IMAGE);
                } else {
                    PUT_CMD_SELF(CAM_START_NEXT_CHUNK);
                }
                break;

            case CAM_RESET_IMAGE:
                singleton_tx_cmd.cmdtype = IMG_TX_CMD_FOOTER;
                if (num_tx_clients > 0) {
                    for (uint8_t i = 0; i < num_tx_clients; i++) {
                        singleton_tx_cmd.tx_complete_sem = &tx_clients[i].img_tx_complete_sem;
                        putq_status = k_msgq_put(tx_clients[i].tx_client_msgq, &singleton_tx_cmd, K_NO_WAIT);
                        if (putq_status != 0) {
                            LOG_ERR("Failed to send footer command to TX client %d: %d", i, putq_status);
                        }
                    }
                    PUT_CMD_SELF(CAM_WAIT_FOR_TX_COMPLETE);
                }
                app_cam_reset_handle(&h_cam_image);
                if (remove_tx_client_flag) PUT_CMD_SELF(CAM_REMOVE_TX_CLIENT);
                if (!stop_capture_flag) PUT_CMD_SELF(CAM_START_NEW_IMAGE);
                header_sent = 0U;
                frame_count++;

                break;

            case CAM_GET_FULL_IMAGE:
                // Handle full image retrieval logic
                break;

            case CAM_REGISTER_TX_CLIENT:
                if (num_tx_clients < MAX_IMG_TX_CLIENTS) {
                    tx_clients[num_tx_clients].tx_client_msgq = read_msg.tx_client_msgq;
                    k_sem_init(&tx_clients[num_tx_clients].img_tx_complete_sem, 0, MAX_SEM_COUNT_PER_CLIENT);
                    num_tx_clients++;
                    LOG_INF("Registered new image TX client, total clients: %d", num_tx_clients);
                } else {
                    LOG_ERR("Max image TX clients reached");
                }
                break;

            case CAM_REMOVE_TX_CLIENT:
                if (header_sent) {
                    remove_tx_client_flag = 1;
                    break;
                }
                if (num_tx_clients > 0) {
                    num_tx_clients--;
                    k_sem_reset(&tx_clients[num_tx_clients].img_tx_complete_sem);
                    remove_tx_client_flag = 0U;
                    if (num_tx_clients == 0) stop_capture_flag = 1U;
                    LOG_INF("Removed an image TX client, remaining clients: %d", num_tx_clients);
                } else {
                    LOG_ERR("No image TX clients to remove");
                }
                break;

            case CAM_WAIT_FOR_TX_COMPLETE:
                k_sleep(K_USEC(10));
                for (uint8_t i = 0; i < num_tx_clients; i++) {
                    k_sem_take(&tx_clients[i].img_tx_complete_sem, K_FOREVER);
                }
                singleton_tx_cmd.data = NULL;
                // /* If message queue is empty and no transfer happening, initiate new transfer */
                // if ((k_msgq_num_used_get(&img_thread_cmds) == 0) && (h_cam_image.xfer_state != CAM_IMG_STATE_PROGRESS)) {
                //     PUT_CMD_SELF(CAM_START_NEW_IMAGE);
                // }
                break;

            case CAM_DEINIT:
                app_cam_deinit(&h_cam_image);
                return;

            default:
                LOG_ERR("Unknown command received: %d", read_msg.command);
        }

    }
#endif
}

K_THREAD_DEFINE(img_capture_thread, 1024, img_capture_main, NULL, NULL, NULL, 0, 0, 0);
