#ifndef THREADING_H
#define THREADING_H

#include <pthread.h>

/* Thread utilities */
typedef void* (*thread_func_t)(void *arg);

/**
 * @brief Create a new thread
 * 
 * @param thread Pointer to pthread_t to store thread handle
 * @param func Thread function
 * @param arg Argument to pass to thread function
 * @param name Thread name (for debugging)
 * @return int 0 on success, error code on failure
 */
int thread_create(pthread_t *thread, thread_func_t func, void *arg, const char *name);

/**
 * @brief Wait for thread to terminate
 * 
 * @param thread Thread handle
 * @return int 0 on success, error code on failure
 */
int thread_join(pthread_t thread);

#endif /* THREADING_H */
