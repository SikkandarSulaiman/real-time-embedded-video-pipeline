#ifndef MAIN_H
#define MAIN_H

#include <stdint.h>
#include <stdbool.h>

/* Global application state */
extern volatile bool g_app_running;
extern volatile bool g_app_initialized;

/* Signal handler */
void signal_handler(int signum);

#endif /* MAIN_H */
