#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdbool.h>

int wifi_manager_init(void);
int wifi_manager_request_up(void);
int wait_for_wifi_up(k_timeout_t timeout);
int wifi_manager_request_down(void);
bool wifi_manager_is_up(void);

#endif /* WIFI_MANAGER_H */
