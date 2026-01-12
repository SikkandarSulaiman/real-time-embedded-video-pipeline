#ifndef LOG_H
#define LOG_H

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

/* Log levels */
typedef enum {
    LOG_LEVEL_ERROR = 0,
    LOG_LEVEL_WARN,
    LOG_LEVEL_INFO,
    LOG_LEVEL_DEBUG,
} log_level_t;

/* Set global log level */
void log_set_level(log_level_t level);
log_level_t log_get_level(void);

/* Get timestamp string */
static inline void log_get_timestamp(char *buf, size_t size) {
    struct timeval tv;
    struct tm *tm_info;
    
    gettimeofday(&tv, NULL);
    tm_info = localtime(&tv.tv_sec);
    
    snprintf(buf, size, "%02d:%02d:%02d.%03ld",
             tm_info->tm_hour, tm_info->tm_min, tm_info->tm_sec,
             tv.tv_usec / 1000);
}

/* Logging macros */
#define LOG_ERROR(fmt, ...) do { \
    if (log_get_level() >= LOG_LEVEL_ERROR) { \
        char ts[32]; log_get_timestamp(ts, sizeof(ts)); \
        const char *file = strrchr(__FILE__, '/'); \
        file = file ? file + 1 : __FILE__; \
        fprintf(stderr, "[%s][ERROR][%s:%d] " fmt "\n", ts, file, __LINE__, ##__VA_ARGS__); \
        fflush(stderr); \
    } \
} while(0)

#define LOG_WARN(fmt, ...) do { \
    if (log_get_level() >= LOG_LEVEL_WARN) { \
        char ts[32]; log_get_timestamp(ts, sizeof(ts)); \
        const char *file = strrchr(__FILE__, '/'); \
        file = file ? file + 1 : __FILE__; \
        fprintf(stderr, "[%s][WARN ][%s:%d] " fmt "\n", ts, file, __LINE__, ##__VA_ARGS__); \
        fflush(stderr); \
    } \
} while(0)

#define LOG_INFO(fmt, ...) do { \
    if (log_get_level() >= LOG_LEVEL_INFO) { \
        char ts[32]; log_get_timestamp(ts, sizeof(ts)); \
        const char *file = strrchr(__FILE__, '/'); \
        file = file ? file + 1 : __FILE__; \
        printf("[%s][INFO ][%s] " fmt "\n", ts, file, ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while(0)

#define LOG_DEBUG(fmt, ...) do { \
    if (log_get_level() >= LOG_LEVEL_DEBUG) { \
        char ts[32]; log_get_timestamp(ts, sizeof(ts)); \
        const char *file = strrchr(__FILE__, '/'); \
        file = file ? file + 1 : __FILE__; \
        printf("[%s][DEBUG][%s:%d] " fmt "\n", ts, file, __LINE__, ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while(0)

#endif /* LOG_H */
