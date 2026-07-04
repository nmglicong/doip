#ifndef UNIFIED_TIMER_H
#define UNIFIED_TIMER_H

#include <stdint.h>
#include <sys/time.h>

typedef enum {
    TIMER_DOIP_ROUTING_ACTIVE,
    TIMER_DOIP_TCP_KEEPALIVE,
    TIMER_UDS_S3,
    TIMER_UDS_P2,
    TIMER_UDS_P2_STAR,
    TIMER_TYPE_MAX
} unified_timer_type_t;

typedef void (*timer_callback_t)(void *arg);

typedef struct {
    unified_timer_type_t type;
    uint8_t active;
    uint8_t repeat;
    uint32_t period_ms;
    struct timeval start_time;
    timer_callback_t callback;
    void *callback_arg;
} unified_timer_t;

void unified_timer_start(unified_timer_t *timer, unified_timer_type_t type,
                         uint32_t ms, uint8_t repeat,
                         timer_callback_t cb, void *arg);
void unified_timer_stop(unified_timer_t *timer);
int  unified_timer_is_expired(unified_timer_t *timer);
void unified_timer_update(unified_timer_t *timer);

#endif
