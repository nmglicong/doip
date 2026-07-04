#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "doip.h"

static uds_process_callback_t g_uds_callback = NULL;

static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;

    if (fd < 0 || buf == NULL) {
        return -1;
    }

    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        sent += (size_t)n;
    }

    return 0;
}

void doip_register_uds_callback(uds_process_callback_t callback) {
    g_uds_callback = callback;
}

const char* doip_state_name(doip_state_t state) {
    switch (state) {
    case DOIP_STATE_IDLE:              return "IDLE";
    case DOIP_STATE_DISCOVERED:        return "DISCOVERED";
    case DOIP_STATE_TCP_CONNECTED:     return "TCP_CONNECTED";
    case DOIP_STATE_ROUTING_ACTIVATED: return "ROUTING_ACTIVATED";
    case DOIP_STATE_DIAGNOSING:        return "DIAGNOSING";
    case DOIP_STATE_ERROR:             return "ERROR";
    default:                           return "UNKNOWN";
    }
}

typedef struct {
    doip_state_t current_state;
    doip_state_t next_state;
    doip_event_t event;
} doip_transition_t;

static const doip_transition_t g_transition_table[] = {
    {DOIP_STATE_IDLE,              DOIP_STATE_DISCOVERED,        DOIP_EVENT_VEHICLE_IDENT_REQ},
    {DOIP_STATE_DISCOVERED,        DOIP_STATE_TCP_CONNECTED,     DOIP_EVENT_TCP_CONNECTED},
    {DOIP_STATE_TCP_CONNECTED,     DOIP_STATE_ROUTING_ACTIVATED, DOIP_EVENT_ROUTING_ACTIVATION_REQ},
    {DOIP_STATE_ROUTING_ACTIVATED, DOIP_STATE_DIAGNOSING,        DOIP_EVENT_DIAGNOSTIC_MSG_RECV},
    {DOIP_STATE_DIAGNOSING,        DOIP_STATE_ROUTING_ACTIVATED, DOIP_EVENT_DIAGNOSTIC_RESP_SENT},
    {DOIP_STATE_DIAGNOSING,        DOIP_STATE_ERROR,             DOIP_EVENT_TIMEOUT},
    {DOIP_STATE_TCP_CONNECTED,     DOIP_STATE_IDLE,              DOIP_EVENT_TCP_DISCONNECTED},
    {DOIP_STATE_ROUTING_ACTIVATED, DOIP_STATE_IDLE,              DOIP_EVENT_TCP_DISCONNECTED},
    {DOIP_STATE_DIAGNOSING,        DOIP_STATE_IDLE,              DOIP_EVENT_TCP_DISCONNECTED},
};

#define TRANSITION_COUNT (sizeof(g_transition_table) / sizeof(g_transition_table[0]))

int doip_state_machine_process(doip_conn_t *conn, doip_event_t event) {
    if (conn == NULL) {
        return -1;
    }

    doip_state_t old_state = conn->state;
    for (size_t i = 0; i < TRANSITION_COUNT; i++) {
        const doip_transition_t *t = &g_transition_table[i];
        if (t->current_state == old_state && t->event == event) {
            conn->state = t->next_state;
            printf("[DoIP State] %s --(%d)--> %s\n",
                   doip_state_name(old_state), event,
                   doip_state_name(conn->state));
            return 0;
        }
    }

    printf("[DoIP State] invalid transition: %s + event %d\n",
           doip_state_name(old_state), event);
    return -1;
}

int doip_init(doip_conn_t *conn, const char *vin, const uint8_t *eid) {
    if (conn == NULL || vin == NULL || eid == NULL) {
        return -1;
    }

    if (strlen(vin) < DOIP_VIN_LEN) {
        return -1;
    }

    memset(conn, 0, sizeof(doip_conn_t));
    conn->state = DOIP_STATE_IDLE;
    conn->tcp_fd = -1;
    conn->udp_fd = -1;
    conn->client_fd = -1;
    memcpy(conn->vin, vin, DOIP_VIN_LEN);
    memcpy(conn->eid, eid, DOIP_EID_LEN);
    return 0;
}

void doip_close_sockets(doip_conn_t *conn) {
    if (conn == NULL) {
        return;
    }

    if (conn->client_fd >= 0) {
        close(conn->client_fd);
        conn->client_fd = -1;
    }
    if (conn->tcp_fd >= 0) {
        close(conn->tcp_fd);
        conn->tcp_fd = -1;
    }
    if (conn->udp_fd >= 0) {
        close(conn->udp_fd);
        conn->udp_fd = -1;
    }
}

int doip_create_sockets(doip_conn_t *conn, int port) {
    if (conn == NULL || port <= 0 || port > 65535) {
        return -1;
    }

    int opt = 1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = INADDR_ANY;

    conn->tcp_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (conn->tcp_fd < 0) {
        perror("[DoIP] create TCP socket failed");
        return -1;
    }
    if (setsockopt(conn->tcp_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0 ||
        bind(conn->tcp_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 ||
        listen(conn->tcp_fd, 5) < 0) {
        perror("[DoIP] setup TCP socket failed");
        doip_close_sockets(conn);
        return -1;
    }

    conn->udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (conn->udp_fd < 0) {
        perror("[DoIP] create UDP socket failed");
        doip_close_sockets(conn);
        return -1;
    }
    if (setsockopt(conn->udp_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0 ||
        bind(conn->udp_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("[DoIP] setup UDP socket failed");
        doip_close_sockets(conn);
        return -1;
    }

    printf("[DoIP] listening on port %d\n", port);
    return 0;
}

static int handle_vehicle_ident(doip_conn_t *conn, struct sockaddr_in *client) {
    if (conn == NULL || client == NULL || conn->udp_fd < 0) {
        return -1;
    }

    uint8_t response[sizeof(doip_header_t) + DOIP_VEHICLE_IDENT_RESP_LEN];
    size_t offset = 0;
    doip_header_t header = {
        .protocol_version = DOIP_PROTOCOL_VERSION,
        .inverse_version  = DOIP_INVERSE_VERSION,
        .payload_type     = htons(DOIP_VEHICLE_IDENT_RESP),
        .payload_length   = htonl(DOIP_VEHICLE_IDENT_RESP_LEN)
    };
    uint16_t logical_addr_net = htons(DOIP_ENTITY_ADDR);

    memcpy(response + offset, &header, sizeof(header)); offset += sizeof(header);
    memcpy(response + offset, conn->vin, DOIP_VIN_LEN); offset += DOIP_VIN_LEN;
    memcpy(response + offset, &logical_addr_net, sizeof(logical_addr_net)); offset += sizeof(logical_addr_net);
    memcpy(response + offset, conn->eid, DOIP_EID_LEN); offset += DOIP_EID_LEN;
    memset(response + offset, 0, DOIP_GID_LEN); offset += DOIP_GID_LEN;
    response[offset++] = 0x00;
    response[offset++] = 0x00;

    if (sendto(conn->udp_fd, response, offset, 0,
               (struct sockaddr*)client, sizeof(*client)) < 0) {
        perror("[DoIP] send vehicle identification response failed");
        return -1;
    }

    printf("[DoIP] vehicle identification response sent\n");
    return 0;
}

static int handle_routing_activation(doip_conn_t *conn, uint8_t *data, uint32_t len) {
    if (conn == NULL || data == NULL || conn->client_fd < 0 ||
        len < DOIP_ROUTING_ACTIVATION_REQ_MIN_LEN) {
        return -1;
    }

    uint16_t source_addr_net;
    memcpy(&source_addr_net, data, sizeof(source_addr_net));
    conn->source_addr = ntohs(source_addr_net);

    uint8_t response[sizeof(doip_header_t) + DOIP_ROUTING_ACTIVATION_RESP_LEN];
    size_t offset = 0;
    uint16_t addr_net;
    doip_header_t header = {
        .protocol_version = DOIP_PROTOCOL_VERSION,
        .inverse_version  = DOIP_INVERSE_VERSION,
        .payload_type     = htons(DOIP_ROUTING_ACTIVATION_RESP),
        .payload_length   = htonl(DOIP_ROUTING_ACTIVATION_RESP_LEN)
    };

    memcpy(response + offset, &header, sizeof(header)); offset += sizeof(header);
    addr_net = htons(conn->source_addr);
    memcpy(response + offset, &addr_net, sizeof(addr_net)); offset += sizeof(addr_net);
    addr_net = htons(DOIP_ENTITY_ADDR);
    memcpy(response + offset, &addr_net, sizeof(addr_net)); offset += sizeof(addr_net);
    response[offset++] = 0x10;
    memset(response + offset, 0, 4); offset += 4;

    if (send_all(conn->client_fd, response, offset) < 0) {
        perror("[DoIP] send routing activation response failed");
        return -1;
    }

    unified_timer_stop(&conn->timers[TIMER_DOIP_ROUTING_ACTIVE]);
    printf("[DoIP] routing activated, source address: 0x%04X\n", conn->source_addr);
    return 0;
}

static int handle_diagnostic_message(doip_conn_t *conn, uint8_t *data, uint32_t len) {
    if (conn == NULL || data == NULL || conn->client_fd < 0 || len < DOIP_DIAG_MSG_ADDR_LEN) {
        return -1;
    }

    if (g_uds_callback == NULL) {
        printf("[DoIP] UDS callback is not registered\n");
        return -1;
    }

    uint16_t tester_addr_net;
    uint16_t target_addr_net;
    memcpy(&tester_addr_net, data, sizeof(tester_addr_net));
    memcpy(&target_addr_net, data + 2, sizeof(target_addr_net));

    uint16_t tester_addr = ntohs(tester_addr_net);
    uint16_t target_addr = ntohs(target_addr_net);
    uint8_t *uds_req = data + DOIP_DIAG_MSG_ADDR_LEN;
    uint32_t uds_req_len = len - DOIP_DIAG_MSG_ADDR_LEN;
    uint8_t *uds_resp = NULL;
    uint32_t uds_resp_len = 0;

    if (target_addr != DOIP_ENTITY_ADDR || uds_req_len == 0) {
        return -1;
    }

    int ret = g_uds_callback(tester_addr, uds_req, uds_req_len, &uds_resp, &uds_resp_len);
    if (ret == 0 && uds_resp != NULL && uds_resp_len > 0) {
        uint8_t response[sizeof(doip_header_t) + DOIP_DIAG_MSG_ADDR_LEN + 4096];
        if (uds_resp_len > sizeof(response) - sizeof(doip_header_t) - DOIP_DIAG_MSG_ADDR_LEN) {
            return -1;
        }

        size_t offset = 0;
        uint32_t payload_len = DOIP_DIAG_MSG_ADDR_LEN + uds_resp_len;
        doip_header_t header = {
            .protocol_version = DOIP_PROTOCOL_VERSION,
            .inverse_version  = DOIP_INVERSE_VERSION,
            .payload_type     = htons(DOIP_DIAGNOSTIC_MESSAGE),
            .payload_length   = htonl(payload_len)
        };

        memcpy(response + offset, &header, sizeof(header)); offset += sizeof(header);
        uint16_t entity_addr_net = htons(DOIP_ENTITY_ADDR);
        memcpy(response + offset, &entity_addr_net, sizeof(entity_addr_net)); offset += sizeof(entity_addr_net);
        memcpy(response + offset, &tester_addr_net, sizeof(tester_addr_net)); offset += sizeof(tester_addr_net);
        memcpy(response + offset, uds_resp, uds_resp_len); offset += uds_resp_len;

        if (send_all(conn->client_fd, response, offset) < 0) {
            perror("[DoIP] send diagnostic response failed");
            return -1;
        }

        doip_state_machine_process(conn, DOIP_EVENT_DIAGNOSTIC_RESP_SENT);
        printf("[DoIP] diagnostic response sent, UDS length: %u\n", uds_resp_len);
    }

    return ret;
}

int doip_process(doip_conn_t *conn, uint8_t *data, int len) {
    if (conn == NULL || data == NULL || len < 0) {
        return -1;
    }

    size_t packet_len = (size_t)len;
    if (packet_len < sizeof(doip_header_t)) {
        return -1;
    }

    doip_header_t *header = (doip_header_t*)data;
    if (header->protocol_version != DOIP_PROTOCOL_VERSION ||
        header->inverse_version != DOIP_INVERSE_VERSION) {
        return -1;
    }

    uint16_t type = ntohs(header->payload_type);
    uint32_t plen = ntohl(header->payload_length);
    if ((size_t)plen != packet_len - sizeof(doip_header_t)) {
        return -1;
    }

    uint8_t *payload = data + sizeof(doip_header_t);

    switch (type) {
    case DOIP_VEHICLE_IDENT_REQ:
        if (plen != 0) {
            return -1;
        }
        doip_state_machine_process(conn, DOIP_EVENT_VEHICLE_IDENT_REQ);
        return handle_vehicle_ident(conn, &conn->client_addr);
    case DOIP_ROUTING_ACTIVATION_REQ:
        doip_state_machine_process(conn, DOIP_EVENT_ROUTING_ACTIVATION_REQ);
        return handle_routing_activation(conn, payload, plen);
    case DOIP_DIAGNOSTIC_MESSAGE:
        doip_state_machine_process(conn, DOIP_EVENT_DIAGNOSTIC_MSG_RECV);
        return handle_diagnostic_message(conn, payload, plen);
    case DOIP_ALIVE_CHECK_REQ:
        if (conn->client_fd < 0 || plen != 0) {
            return -1;
        }
        doip_state_machine_process(conn, DOIP_EVENT_ALIVE_CHECK);
        header->payload_type = htons(DOIP_ALIVE_CHECK_RESP);
        header->payload_length = htonl(0);
        if (send_all(conn->client_fd, header, sizeof(doip_header_t)) < 0) {
            perror("[DoIP] send alive check response failed");
            return -1;
        }
        return 0;
    default:
        printf("[DoIP] unsupported payload type: 0x%04X\n", type);
        return -1;
    }
}

int doip_process_tcp_stream(doip_conn_t *conn, const uint8_t *data, size_t len) {
    if (conn == NULL || data == NULL) {
        return -1;
    }
    if (len == 0) {
        return 0;
    }
    if (len > sizeof(conn->tcp_buf) - conn->tcp_len) {
        conn->tcp_len = 0;
        return -1;
    }

    memcpy(conn->tcp_buf + conn->tcp_len, data, len);
    conn->tcp_len += len;

    while (conn->tcp_len >= sizeof(doip_header_t)) {
        doip_header_t *header = (doip_header_t*)conn->tcp_buf;
        if (header->protocol_version != DOIP_PROTOCOL_VERSION ||
            header->inverse_version != DOIP_INVERSE_VERSION) {
            conn->tcp_len = 0;
            return -1;
        }

        uint32_t plen = ntohl(header->payload_length);
        size_t packet_len = sizeof(doip_header_t) + (size_t)plen;
        if (packet_len > sizeof(conn->tcp_buf)) {
            conn->tcp_len = 0;
            return -1;
        }
        if (conn->tcp_len < packet_len) {
            break;
        }

        if (doip_process(conn, conn->tcp_buf, (int)packet_len) != 0) {
            conn->tcp_len = 0;
            return -1;
        }

        size_t remaining = conn->tcp_len - packet_len;
        if (remaining > 0) {
            memmove(conn->tcp_buf, conn->tcp_buf + packet_len, remaining);
        }
        conn->tcp_len = remaining;
    }

    return 0;
}

void on_doip_routing_timeout(void *arg) {
    doip_conn_t *conn = (doip_conn_t *)arg;
    if (conn == NULL) {
        return;
    }

    printf("[DoIP] routing activation timeout\n");
    doip_state_machine_process(conn, DOIP_EVENT_TIMEOUT);
    if (conn->client_fd >= 0) {
        close(conn->client_fd);
        conn->client_fd = -1;
    }
}

void on_doip_keepalive_timeout(void *arg) {
    doip_conn_t *conn = (doip_conn_t *)arg;
    if (conn == NULL) {
        return;
    }

    printf("[DoIP] TCP keepalive timeout\n");
    doip_state_machine_process(conn, DOIP_EVENT_TCP_DISCONNECTED);
}
