#ifndef CONNECTION_MANAGER_H
#define CONNECTION_MANAGER_H

#include <stdbool.h>

int connection_manager_init(void);
int connection_manager_request_wifi(bool enable);
void connection_manager_refresh_state(void);
bool connection_manager_control_link_ready(void);
bool connection_manager_tcp_connected(void);
bool connection_manager_wifi_up(void);

#endif /* CONNECTION_MANAGER_H */
