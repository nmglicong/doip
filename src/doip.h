#ifndef DOIP_H
#define DOIP_H

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "unified_timer.h"

#define DOIP_PROTOCOL_VERSION       0x02
#define DOIP_INVERSE_VERSION        0xFD

#define DOIP_VEHICLE_IDENT_REQ      0x0001
#define DOIP_VEHICLE_IDENT_RESP     0x0004
#define DOIP_ROUTING_ACTIVATION_REQ 0x0005
#define DOIP_ROUTING_ACTIVATION_RESP 0x0006
#define DOIP_DIAGNOSTIC_MESSAGE     0x8001
#define DOIP_ALIVE_CHECK_REQ        0x0007
#define DOIP_ALIVE_CHECK_RESP       0x0008

#define DOIP_VIN_LEN                17
#define DOIP_EID_LEN                6
#define DOIP_GID_LEN                6
#define DOIP_VEHICLE_IDENT_RESP_LEN 33
#define DOIP_ROUTING_ACTIVATION_REQ_MIN_LEN 7
#define DOIP_ROUTING_ACTIVATION_RESP_LEN 9
#define DOIP_DIAG_MSG_ADDR_LEN      4
#define DOIP_ENTITY_ADDR            0x0E80
#define DOIP_RECV_BUF_SIZE          65536

typedef enum {
    DOIP_STATE_IDLE = 0,
    DOIP_STATE_DISCOVERED,
    DOIP_STATE_TCP_CONNECTED,
    DOIP_STATE_ROUTING_ACTIVATED,
    DOIP_STATE_DIAGNOSING,
    DOIP_STATE_ERROR
} doip_state_t;

typedef enum {
    DOIP_EVENT_VEHICLE_IDENT_REQ = 0,
    DOIP_EVENT_TCP_CONNECTED,
    DOIP_EVENT_ROUTING_ACTIVATION_REQ,
    DOIP_EVENT_DIAGNOSTIC_MSG_RECV,
    DOIP_EVENT_DIAGNOSTIC_RESP_SENT,
    DOIP_EVENT_ALIVE_CHECK,
    DOIP_EVENT_TCP_DISCONNECTED,
    DOIP_EVENT_TIMEOUT,
    DOIP_EVENT_ERROR
} doip_event_t;

typedef struct __attribute__((packed)) {
    uint8_t  protocol_version;
    uint8_t  inverse_version;
    uint16_t payload_type;
    uint32_t payload_length;
} doip_header_t;

typedef int (*uds_process_callback_t)(uint16_t source_addr,
                                      uint8_t *data, uint32_t len,
                                      uint8_t **response, uint32_t *resp_len);

typedef struct {
    int tcp_fd;
    int udp_fd;
    int client_fd;
    struct sockaddr_in client_addr;
    doip_state_t state;
    uint16_t source_addr;
    uint8_t vin[DOIP_VIN_LEN];
    uint8_t eid[DOIP_EID_LEN];
    uint8_t recv_buf[DOIP_RECV_BUF_SIZE];
    uint8_t tcp_buf[DOIP_RECV_BUF_SIZE];
    size_t tcp_len;
    unified_timer_t timers[TIMER_TYPE_MAX];
} doip_conn_t;

int  doip_init(doip_conn_t *conn, const char *vin, const uint8_t *eid);
int  doip_create_sockets(doip_conn_t *conn, int port);
void doip_close_sockets(doip_conn_t *conn);
int  doip_process(doip_conn_t *conn, uint8_t *data, int len);
int  doip_process_tcp_stream(doip_conn_t *conn, const uint8_t *data, size_t len);
void doip_register_uds_callback(uds_process_callback_t callback);
int  doip_state_machine_process(doip_conn_t *conn, doip_event_t event);
const char* doip_state_name(doip_state_t state);
void on_doip_routing_timeout(void *arg);
void on_doip_keepalive_timeout(void *arg);

#endif
