#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <unistd.h>

#include "doip.h"
#include "uds.h"

#define MAX_EVENTS 10
#define DOIP_PORT 13400

static int set_nonblocking(int fd) {
    if (fd < 0) {
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void close_client(doip_conn_t *conn, int epoll_fd) {
    if (conn == NULL || conn->client_fd < 0) {
        return;
    }

    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, conn->client_fd, NULL);
    close(conn->client_fd);
    conn->client_fd = -1;
    doip_state_machine_process(conn, DOIP_EVENT_TCP_DISCONNECTED);
}

int main(void) {
    doip_conn_t conn;
    const uint8_t eid[DOIP_EID_LEN] = {0x00, 0x50, 0xC2, 0x45, 0x00, 0x01};
    struct epoll_event ev;
    struct epoll_event events[MAX_EVENTS];

    if (doip_init(&conn, "WDD21234567890123", eid) != 0) {
        fprintf(stderr, "[Main] DoIP initialization failed\n");
        return EXIT_FAILURE;
    }

    if (doip_create_sockets(&conn, DOIP_PORT) != 0) {
        return EXIT_FAILURE;
    }

    if (set_nonblocking(conn.tcp_fd) != 0 || set_nonblocking(conn.udp_fd) != 0) {
        perror("[Main] set listening sockets nonblocking failed");
        doip_close_sockets(&conn);
        return EXIT_FAILURE;
    }

    uds_init();

    int epoll_fd = epoll_create1(0);
    if (epoll_fd < 0) {
        perror("[Main] epoll_create1 failed");
        doip_close_sockets(&conn);
        return EXIT_FAILURE;
    }

    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = conn.tcp_fd;
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, conn.tcp_fd, &ev) < 0) {
        perror("[Main] epoll add TCP failed");
        close(epoll_fd);
        doip_close_sockets(&conn);
        return EXIT_FAILURE;
    }

    ev.data.fd = conn.udp_fd;
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, conn.udp_fd, &ev) < 0) {
        perror("[Main] epoll add UDP failed");
        close(epoll_fd);
        doip_close_sockets(&conn);
        return EXIT_FAILURE;
    }

    printf("[Main] DoIP + UDS server started\n");

    while (1) {
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, 100);
        if (nfds < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("[Main] epoll_wait failed");
            break;
        }

        for (int i = 0; i < nfds; i++) {
            int fd = events[i].data.fd;

            if (fd == conn.tcp_fd) {
                struct sockaddr_in client_addr;
                socklen_t addr_len = sizeof(client_addr);
                int client_fd = accept(conn.tcp_fd, (struct sockaddr*)&client_addr, &addr_len);
                if (client_fd < 0) {
                    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        perror("[Main] accept failed");
                    }
                    continue;
                }

                if (conn.client_fd >= 0) {
                    close(client_fd);
                    printf("[Main] rejected extra TCP client\n");
                    continue;
                }

                if (set_nonblocking(client_fd) != 0) {
                    perror("[Main] set client nonblocking failed");
                    close(client_fd);
                    continue;
                }

                conn.client_fd = client_fd;
                conn.client_addr = client_addr;
                ev.events = EPOLLIN | EPOLLRDHUP;
                ev.data.fd = conn.client_fd;
                if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, conn.client_fd, &ev) < 0) {
                    perror("[Main] epoll add client failed");
                    close_client(&conn, epoll_fd);
                    continue;
                }

                doip_state_machine_process(&conn, DOIP_EVENT_TCP_CONNECTED);
                unified_timer_start(&conn.timers[TIMER_DOIP_ROUTING_ACTIVE],
                                    TIMER_DOIP_ROUTING_ACTIVE, 2000, 0,
                                    on_doip_routing_timeout, &conn);
                printf("[Main] TCP client connected\n");

            } else if (fd == conn.udp_fd) {
                socklen_t addr_len = sizeof(conn.client_addr);
                ssize_t len = recvfrom(fd, conn.recv_buf, sizeof(conn.recv_buf), 0,
                                       (struct sockaddr*)&conn.client_addr, &addr_len);
                if (len < 0) {
                    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        perror("[Main] recvfrom failed");
                    }
                    continue;
                }

                doip_process(&conn, conn.recv_buf, (int)len);

            } else if (fd == conn.client_fd) {
                if (events[i].events & (EPOLLHUP | EPOLLERR | EPOLLRDHUP)) {
                    close_client(&conn, epoll_fd);
                    printf("[Main] TCP client disconnected\n");
                    continue;
                }

                ssize_t len = recv(fd, conn.recv_buf, sizeof(conn.recv_buf), 0);
                if (len < 0) {
                    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        perror("[Main] recv failed");
                        close_client(&conn, epoll_fd);
                    }
                } else if (len == 0) {
                    close_client(&conn, epoll_fd);
                    printf("[Main] TCP client disconnected\n");
                } else {
                    if (doip_process_tcp_stream(&conn, conn.recv_buf, (size_t)len) != 0) {
                        close_client(&conn, epoll_fd);
                        printf("[Main] invalid TCP DoIP stream, client disconnected\n");
                    }
                }
            }
        }

        for (int i = 0; i < TIMER_TYPE_MAX; i++) {
            unified_timer_update(&conn.timers[i]);
        }

        uds_session_t *sess = uds_get_session();
        if (sess != NULL) {
            unified_timer_update(&sess->s3_timer);
            unified_timer_update(&sess->p2_timer);
            unified_timer_update(&sess->p2_star_timer);
        }
    }

    close(epoll_fd);
    doip_close_sockets(&conn);
    return EXIT_FAILURE;
}
