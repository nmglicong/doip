#include "unified_timer.h"

#include <stdint.h>

void unified_timer_start(unified_timer_t *timer, unified_timer_type_t type,
                         uint32_t ms, uint8_t repeat,
                         timer_callback_t cb, void *arg) {
    if (timer == NULL) {
        return;
    }

    timer->type = type;
    timer->active = 1;
    timer->repeat = repeat;
    timer->period_ms = ms;
    timer->callback = cb;
    timer->callback_arg = arg;
    gettimeofday(&timer->start_time, NULL);
}

void unified_timer_stop(unified_timer_t *timer) {
    if (timer == NULL) {
        return;
    }

    timer->active = 0;
}

int unified_timer_is_expired(unified_timer_t *timer) {
    if (timer == NULL) {
        return 0;
    }

    if (!timer->active) return 0;
    struct timeval now;
    gettimeofday(&now, NULL);
    int64_t sec_delta = (int64_t)now.tv_sec - (int64_t)timer->start_time.tv_sec;
    int64_t usec_delta = (int64_t)now.tv_usec - (int64_t)timer->start_time.tv_usec;
    int64_t elapsed_ms = sec_delta * 1000 + usec_delta / 1000;
    return elapsed_ms >= 0 && (uint64_t)elapsed_ms >= timer->period_ms;
}

void unified_timer_update(unified_timer_t *timer) {
    if (timer == NULL) {
        return;
    }

    if (unified_timer_is_expired(timer)) {
        if (timer->callback != NULL) {
            timer->callback(timer->callback_arg);
        }
        if (timer->repeat) {
            gettimeofday(&timer->start_time, NULL);
        } else {
            timer->active = 0;
        }
    }
}
