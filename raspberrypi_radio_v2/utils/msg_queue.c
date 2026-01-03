#define _GNU_SOURCE
#include "msg_queue.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>

/* Message queue structure */
struct msg_queue {
    void *buffer;
    size_t msg_size;
    size_t max_msgs;
    size_t count;
    size_t head;
    size_t tail;
    pthread_mutex_t mutex;
    pthread_cond_t cond_not_empty;
    pthread_cond_t cond_not_full;
};

msg_queue_t msg_queue_new(size_t queue_depth, size_t msg_size) {
    if (queue_depth == 0 || msg_size == 0) {
        LOG_ERROR("Invalid queue parameters: depth=%zu, size=%zu", queue_depth, msg_size);
        return NULL;
    }
    
    msg_queue_t queue = (msg_queue_t)calloc(1, sizeof(struct msg_queue));
    if (!queue) {
        LOG_ERROR("Failed to allocate queue structure");
        return NULL;
    }
    
    queue->buffer = calloc(queue_depth, msg_size);
    if (!queue->buffer) {
        LOG_ERROR("Failed to allocate queue buffer");
        free(queue);
        return NULL;
    }
    
    queue->msg_size = msg_size;
    queue->max_msgs = queue_depth;
    queue->count = 0;
    queue->head = 0;
    queue->tail = 0;
    
    pthread_mutex_init(&queue->mutex, NULL);
    pthread_cond_init(&queue->cond_not_empty, NULL);
    pthread_cond_init(&queue->cond_not_full, NULL);
    
    LOG_DEBUG("Message queue created: depth=%zu, msg_size=%zu", queue_depth, msg_size);
    return queue;
}

void msg_queue_delete(msg_queue_t queue) {
    if (!queue) return;
    
    pthread_mutex_destroy(&queue->mutex);
    pthread_cond_destroy(&queue->cond_not_empty);
    pthread_cond_destroy(&queue->cond_not_full);
    
    free(queue->buffer);
    free(queue);
    
    LOG_DEBUG("Message queue deleted");
}

int msg_queue_put(msg_queue_t queue, const void *msg_ptr, uint8_t msg_prio, uint32_t timeout_ms) {
    if (!queue || !msg_ptr) {
        return -EINVAL;
    }
    
    (void)msg_prio; /* Priority not implemented yet */
    
    struct timespec ts;
    int use_timeout = (timeout_ms != MSG_QUEUE_WAIT_FOREVER);
    
    if (use_timeout && timeout_ms > 0) {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
    }
    
    pthread_mutex_lock(&queue->mutex);
    
    /* Wait for space */
    while (queue->count >= queue->max_msgs) {
        if (timeout_ms == MSG_QUEUE_NO_WAIT) {
            pthread_mutex_unlock(&queue->mutex);
            return -EAGAIN;
        }
        
        int ret;
        if (use_timeout) {
            ret = pthread_cond_timedwait(&queue->cond_not_full, &queue->mutex, &ts);
        } else {
            ret = pthread_cond_wait(&queue->cond_not_full, &queue->mutex);
        }
        
        if (ret == ETIMEDOUT) {
            pthread_mutex_unlock(&queue->mutex);
            return -ETIMEDOUT;
        }
    }
    
    /* Copy message */
    void *dest = (uint8_t*)queue->buffer + (queue->tail * queue->msg_size);
    memcpy(dest, msg_ptr, queue->msg_size);
    
    queue->tail = (queue->tail + 1) % queue->max_msgs;
    queue->count++;
    
    pthread_cond_signal(&queue->cond_not_empty);
    pthread_mutex_unlock(&queue->mutex);
    
    return 0;
}

int msg_queue_get(msg_queue_t queue, void *msg_ptr, uint8_t *msg_prio, uint32_t timeout_ms) {
    if (!queue || !msg_ptr) {
        return -EINVAL;
    }
    
    (void)msg_prio; /* Priority not implemented yet */
    
    struct timespec ts;
    int use_timeout = (timeout_ms != MSG_QUEUE_WAIT_FOREVER);
    
    if (use_timeout && timeout_ms > 0) {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (timeout_ms % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
    }
    
    pthread_mutex_lock(&queue->mutex);
    
    /* Wait for message */
    while (queue->count == 0) {
        if (timeout_ms == MSG_QUEUE_NO_WAIT) {
            pthread_mutex_unlock(&queue->mutex);
            return -EAGAIN;
        }
        
        int ret;
        if (use_timeout) {
            ret = pthread_cond_timedwait(&queue->cond_not_empty, &queue->mutex, &ts);
        } else {
            ret = pthread_cond_wait(&queue->cond_not_empty, &queue->mutex);
        }
        
        if (ret == ETIMEDOUT) {
            pthread_mutex_unlock(&queue->mutex);
            return -ETIMEDOUT;
        }
    }
    
    /* Copy message */
    void *src = (uint8_t*)queue->buffer + (queue->head * queue->msg_size);
    memcpy(msg_ptr, src, queue->msg_size);
    
    queue->head = (queue->head + 1) % queue->max_msgs;
    queue->count--;
    
    pthread_cond_signal(&queue->cond_not_full);
    pthread_mutex_unlock(&queue->mutex);
    
    return 0;
}

size_t msg_queue_get_count(msg_queue_t queue) {
    if (!queue) return 0;
    
    pthread_mutex_lock(&queue->mutex);
    size_t count = queue->count;
    pthread_mutex_unlock(&queue->mutex);
    
    return count;
}

size_t msg_queue_get_space(msg_queue_t queue) {
    if (!queue) return 0;
    
    pthread_mutex_lock(&queue->mutex);
    size_t space = queue->max_msgs - queue->count;
    pthread_mutex_unlock(&queue->mutex);
    
    return space;
}

int msg_queue_reset(msg_queue_t queue) {
    if (!queue) return -EINVAL;
    
    pthread_mutex_lock(&queue->mutex);
    
    queue->head = 0;
    queue->tail = 0;
    queue->count = 0;
    
    /* Wake up all waiting threads */
    pthread_cond_broadcast(&queue->cond_not_empty);
    pthread_cond_broadcast(&queue->cond_not_full);
    
    pthread_mutex_unlock(&queue->mutex);
    
    LOG_DEBUG("Message queue reset");
    return 0;
}
