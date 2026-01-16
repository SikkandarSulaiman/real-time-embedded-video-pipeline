#ifndef CONNECTION_MANAGER_H
#define CONNECTION_MANAGER_H

#include <stdbool.h>

int connection_manager_init(void);
int connection_manager_request_wifi(bool enable);

#endif /* CONNECTION_MANAGER_H */
