#ifndef QUEUE_H
#define QUEUE_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>

/* Generic queue entry */
typedef struct {
    void *data;
    uint32_t size;
    bool valid;
} queue_entry_t;

/* Generic queue structure */
typedef struct {
    queue_entry_t *entries;
    uint32_t capacity;
    uint32_t entry_max_size;
    int head;
    int tail;
    pthread_mutex_t mutex;
} queue_t;

/* Queue operations */
int queue_init(queue_t *queue, uint32_t capacity, uint32_t entry_max_size);
void queue_destroy(queue_t *queue);
bool queue_is_full(queue_t *queue);
bool queue_is_empty(queue_t *queue);
int queue_push(queue_t *queue, const void *data, uint32_t size);
int queue_pop(queue_t *queue, void **data, uint32_t *size);

#endif /* QUEUE_H */
