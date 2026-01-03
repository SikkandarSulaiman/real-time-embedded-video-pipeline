#include "queue.h"
#include <stdlib.h>
#include <string.h>

int queue_init(queue_t *queue, uint32_t capacity, uint32_t entry_max_size) {
    if (!queue || capacity == 0 || entry_max_size == 0) {
        return -1;
    }
    
    queue->entries = calloc(capacity, sizeof(queue_entry_t));
    if (!queue->entries) {
        return -1;
    }
    
    /* Allocate data buffers for each entry */
    for (uint32_t i = 0; i < capacity; i++) {
        queue->entries[i].data = malloc(entry_max_size);
        if (!queue->entries[i].data) {
            /* Cleanup on failure */
            for (uint32_t j = 0; j < i; j++) {
                free(queue->entries[j].data);
            }
            free(queue->entries);
            return -1;
        }
        queue->entries[i].valid = false;
    }
    
    queue->capacity = capacity;
    queue->entry_max_size = entry_max_size;
    queue->head = 0;
    queue->tail = 0;
    pthread_mutex_init(&queue->mutex, NULL);
    
    return 0;
}

void queue_destroy(queue_t *queue) {
    if (!queue || !queue->entries) {
        return;
    }
    
    for (uint32_t i = 0; i < queue->capacity; i++) {
        if (queue->entries[i].data) {
            free(queue->entries[i].data);
        }
    }
    
    free(queue->entries);
    pthread_mutex_destroy(&queue->mutex);
    
    memset(queue, 0, sizeof(queue_t));
}

bool queue_is_full(queue_t *queue) {
    if (!queue) return true;
    int next_head = (queue->head + 1) % queue->capacity;
    return (next_head == queue->tail);
}

bool queue_is_empty(queue_t *queue) {
    if (!queue) return true;
    return (queue->head == queue->tail);
}

int queue_push(queue_t *queue, const void *data, uint32_t size) {
    if (!queue || !data || size == 0 || size > queue->entry_max_size) {
        return -1;
    }
    
    pthread_mutex_lock(&queue->mutex);
    
    if (queue_is_full(queue)) {
        pthread_mutex_unlock(&queue->mutex);
        return -1; /* Queue full */
    }
    
    queue_entry_t *entry = &queue->entries[queue->head];
    memcpy(entry->data, data, size);
    entry->size = size;
    entry->valid = true;
    
    queue->head = (queue->head + 1) % queue->capacity;
    
    pthread_mutex_unlock(&queue->mutex);
    
    return 0;
}

int queue_pop(queue_t *queue, void **data, uint32_t *size) {
    if (!queue || !data || !size) {
        return -1;
    }
    
    pthread_mutex_lock(&queue->mutex);
    
    if (queue_is_empty(queue)) {
        pthread_mutex_unlock(&queue->mutex);
        return -1; /* Queue empty */
    }
    
    queue_entry_t *entry = &queue->entries[queue->tail];
    *data = entry->data;
    *size = entry->size;
    
    queue->tail = (queue->tail + 1) % queue->capacity;
    
    pthread_mutex_unlock(&queue->mutex);
    
    return 0;
}
