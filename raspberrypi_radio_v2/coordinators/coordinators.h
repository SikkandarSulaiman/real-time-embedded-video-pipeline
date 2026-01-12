#ifndef COORDINATORS_H
#define COORDINATORS_H

#include <stdint.h>
#include <stdbool.h>

/* Control Flow Coordinator API */
struct control_flow_coordinator_ops {
    int (*init)(void);
};
extern const struct control_flow_coordinator_ops control_flow_coordinator;

/* Image Flow Coordinator API */
struct image_flow_coordinator_ops {
    int (*init)(void);
};
extern const struct image_flow_coordinator_ops image_flow_coordinator;

#endif /* COORDINATORS_H */
