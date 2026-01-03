#include "log.h"

static log_level_t current_log_level = LOG_LEVEL_INFO;

void log_set_level(log_level_t level) {
    current_log_level = level;
}

log_level_t log_get_level(void) {
    return current_log_level;
}
