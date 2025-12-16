#ifndef BLE_MANAGER_H
#define BLE_MANAGER_H

#include <zephyr/types.h>

int ble_manager_init(void);
int ble_manager_send_img_header(uint32_t frame_size);
int ble_manager_send_img_data(const uint8_t *buf, uint16_t len);
int ble_manager_send_client_status(uint8_t cam_model, uint8_t resolution);
bool ble_manager_is_connected(void);

#endif /* BLE_MANAGER_H */
