#define _GNU_SOURCE
#include "threading.h"
#include "log.h"
#include <stdlib.h>
#include <errno.h>

int thread_create(pthread_t *thread, thread_func_t func, void *arg, const char *name) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
    
    int ret = pthread_create(thread, &attr, func, arg);
    pthread_attr_destroy(&attr);
    
    if (ret != 0) {
        LOG_ERROR("Failed to create thread '%s': %d", name, ret);
        return ret;
    }
    
    #ifdef __linux__
    if (name) {
        pthread_setname_np(*thread, name);
    }
    #endif
    
    LOG_INFO("Created thread '%s'", name);
    return 0;
}

int thread_join(pthread_t thread) {
    return pthread_join(thread, NULL);
}
