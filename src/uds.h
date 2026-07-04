#ifndef UDS_H
#define UDS_H

#include <stdint.h>
#include "unified_timer.h"

typedef struct {
    uint8_t current_session;
    uint8_t pending_response;
    uint8_t pending_data[256];
    uint32_t pending_len;
    unified_timer_t s3_timer;
    unified_timer_t p2_timer;
    unified_timer_t p2_star_timer;
} uds_session_t;

void uds_init(void);
uds_session_t* uds_get_session(void);
void on_uds_s3_timeout(void *arg);
void on_uds_p2_timeout(void *arg);
void on_uds_p2_star_timeout(void *arg);

#endif
