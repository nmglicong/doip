#include <stdio.h>
#include <string.h>

#include "doip.h"
#include "uds.h"

static uds_session_t g_session;
static uint8_t g_response[256];

static int uds_negative_response(uint8_t sid, uint8_t nrc,
                                 uint8_t **resp, uint32_t *rlen) {
    if (resp == NULL || rlen == NULL) {
        return -1;
    }

    g_response[0] = 0x7F;
    g_response[1] = sid;
    g_response[2] = nrc;
    *resp = g_response;
    *rlen = 3;
    return 0;
}

void on_uds_s3_timeout(void *arg) {
    uds_session_t *sess = (uds_session_t *)arg;
    if (sess == NULL) {
        return;
    }

    printf("[UDS] S3 timeout, back to default session\n");
    sess->current_session = 0x01;
}

void on_uds_p2_timeout(void *arg) {
    uds_session_t *sess = (uds_session_t *)arg;
    if (sess == NULL) {
        return;
    }

    printf("[UDS] P2 timeout, response pending\n");
    sess->pending_response = 1;
    sess->pending_data[0] = 0x7F;
    sess->pending_data[1] = 0x22;
    sess->pending_data[2] = 0x78;
    sess->pending_len = 3;
    unified_timer_start(&sess->p2_star_timer, TIMER_UDS_P2_STAR,
                        5000, 0, on_uds_p2_star_timeout, sess);
}

void on_uds_p2_star_timeout(void *arg) {
    uds_session_t *sess = (uds_session_t *)arg;
    if (sess == NULL) {
        return;
    }

    printf("[UDS] P2* timeout, final response ready\n");
    sess->pending_response = 1;
    sess->pending_data[0] = 0x62;
    sess->pending_data[1] = 0x12;
    sess->pending_data[2] = 0x34;
    sess->pending_len = 3;
}

static void uds_session_change(uint8_t new_session) {
    g_session.current_session = new_session;
    unified_timer_start(&g_session.s3_timer, TIMER_UDS_S3,
                        5000, 0, on_uds_s3_timeout, &g_session);
    printf("[UDS] enter session 0x%02X, S3 timer started\n", new_session);
}

static void uds_session_keep_alive(void) {
    unified_timer_start(&g_session.s3_timer, TIMER_UDS_S3,
                        5000, 0, on_uds_s3_timeout, &g_session);
}

static int uds_handle_session_control(uint8_t sid, uint8_t *data, uint32_t len,
                                      uint8_t **resp, uint32_t *rlen) {
    if (len < 1) {
        return uds_negative_response(sid, 0x13, resp, rlen);
    }

    uint8_t session = data[0];
    g_response[0] = 0x50;
    g_response[1] = session;
    g_response[2] = 0x00;
    g_response[3] = 0x00;
    uds_session_change(session);
    *resp = g_response;
    *rlen = 4;
    return 0;
}

static int uds_handle_read_data(uint8_t sid, uint8_t *data, uint32_t len,
                                uint8_t **resp, uint32_t *rlen) {
    if (len < 2) {
        return uds_negative_response(sid, 0x13, resp, rlen);
    }

    unified_timer_start(&g_session.p2_timer, TIMER_UDS_P2,
                        50, 0, on_uds_p2_timeout, &g_session);
    g_session.pending_response = 0;
    *resp = NULL;
    *rlen = 0;
    printf("[UDS] received ReadDataByIdentifier 0x%02X%02X\n", data[0], data[1]);
    return 0;
}

static int uds_handle_tester_present(uint8_t sid, uint8_t *data, uint32_t len,
                                     uint8_t **resp, uint32_t *rlen) {
    if (len < 1) {
        return uds_negative_response(sid, 0x13, resp, rlen);
    }

    uds_session_keep_alive();
    g_response[0] = 0x7E;
    g_response[1] = data[0];
    *resp = g_response;
    *rlen = 2;
    printf("[UDS] tester present 0x%02X\n", data[0]);
    return 0;
}

static int uds_process(uint16_t source_addr,
                       uint8_t *data, uint32_t len,
                       uint8_t **response, uint32_t *resp_len) {
    (void)source_addr;

    if (response == NULL || resp_len == NULL) {
        return -1;
    }
    *response = NULL;
    *resp_len = 0;

    if (data == NULL || len == 0) {
        return -1;
    }

    if (g_session.pending_response) {
        *response = g_session.pending_data;
        *resp_len = g_session.pending_len;
        g_session.pending_response = 0;
        return 0;
    }

    uint8_t sid = data[0];
    printf("[UDS] received service 0x%02X\n", sid);

    switch (sid) {
    case 0x10:
        return uds_handle_session_control(sid, data + 1, len - 1, response, resp_len);
    case 0x22:
        return uds_handle_read_data(sid, data + 1, len - 1, response, resp_len);
    case 0x3E:
        return uds_handle_tester_present(sid, data + 1, len - 1, response, resp_len);
    default:
        printf("[UDS] unsupported service 0x%02X\n", sid);
        return uds_negative_response(sid, 0x11, response, resp_len);
    }
}

void uds_init(void) {
    memset(&g_session, 0, sizeof(g_session));
    g_session.current_session = 0x01;
    g_session.pending_response = 0;
    doip_register_uds_callback(uds_process);
    printf("[UDS] initialized, current session: default\n");
}

uds_session_t* uds_get_session(void) {
    return &g_session;
}
