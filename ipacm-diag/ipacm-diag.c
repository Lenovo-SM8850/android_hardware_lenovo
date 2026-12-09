// SPDX-License-Identifier: Apache-2.0

#include <cutils/sockets.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>

typedef struct {
    uint16_t line;
    uint16_t ssid;
    uint32_t mask;
    const char *format;
    const char *file;
} msg_const_type;

_Static_assert(offsetof(msg_const_type, ssid) == 2, "DIAG SSID offset");
_Static_assert(offsetof(msg_const_type, mask) == 4, "DIAG mask offset");
_Static_assert(offsetof(msg_const_type, format) == 8, "DIAG format offset");
_Static_assert(offsetof(msg_const_type, file) == 16, "DIAG file offset");
_Static_assert(sizeof(msg_const_type) == 24, "DIAG message size");

extern uint8_t Diag_LSM_Init(uint8_t *environment);
extern void msg_sprintf(const msg_const_type *message, ...);

typedef struct {
    char user_data[256];
} ipacm_log_buffer_t;

static const char kDiagFile[] = "vendor/qcom/proprietary/data/ipacm-diag/src/ipacmdiag_main.c";

static const msg_const_type kSocketError = {
    .line = 136,
    .ssid = 65,
    .mask = 8,
    .format = "%s(): Can't get socket file descriptor",
    .file = kDiagFile,
};

static const msg_const_type kStarted = {
    .line = 188,
    .ssid = 65,
    .mask = 2,
    .format = "%s(): Start IPACM_LOG Successfully",
    .file = kDiagFile,
};

static const msg_const_type kSelectError = {
    .line = 200,
    .ssid = 65,
    .mask = 8,
    .format = "%s(): Error in select, errno:%d",
    .file = kDiagFile,
};

static const msg_const_type kEmptyDatagram = {
    .line = 216,
    .ssid = 65,
    .mask = 2,
    .format = "%s(): Completed full recv from ipacm callback",
    .file = kDiagFile,
};

static const msg_const_type kReceiveError = {
    .line = 220,
    .ssid = 65,
    .mask = 8,
    .format = "%s(): recvfrom returned error, errno:%d",
    .file = kDiagFile,
};

static const msg_const_type kDatagram = {
    .line = 227,
    .ssid = 65,
    .mask = 2,
    .format = "%s(): get %s\n",
    .file = kDiagFile,
};

static int create_ipacm_log_socket(void) {
    const int fd = android_get_control_socket("ipacm_log_file");
    if (fd < 0) {
        msg_sprintf(&kSocketError, __func__, 0, 0, 0);
        exit(0);
    }

    printf("server create ipacm_log socket successfully (%d)\n", fd);
    const struct timeval timeout = {.tv_sec = 0, .tv_usec = 100000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    const int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

int main(int argc __attribute__((unused)), char **argv __attribute__((unused))) {
    if (Diag_LSM_Init(NULL) != 1) {
        perror("Diag_LSM_Init failed !!");
    }

    ipacm_log_buffer_t buffer = {0};
    struct sockaddr_storage sender = {0};
    socklen_t sender_len = sizeof(sender);
    const int listen_fd = create_ipacm_log_socket();
    puts(" Start IPACM_LOG Successfully");
    msg_sprintf(&kStarted, __func__, 0, 0, 0);

    fd_set sockets = {0};
    FD_SET(listen_fd, &sockets);
    while (1) {
        fd_set ready = sockets;
        if (select(listen_fd + 1, &ready, NULL, NULL, NULL) < 0) {
            msg_sprintf(&kSelectError, __func__, errno, 0, 0);
            if (errno != EINTR) {
                return -1;
            }
            continue;
        }

        for (int fd = 0; fd <= listen_fd; ++fd) {
            if (!FD_ISSET(fd, &ready) || fd != listen_fd) {
                continue;
            }
            // Reserve the final zero byte for the DIAG string formatter.
            const ssize_t received = recvfrom(fd, buffer.user_data, sizeof(buffer.user_data) - 1,
                                              0, (struct sockaddr *)&sender, &sender_len);
            if (received > 0) {
                msg_sprintf(&kDatagram, __func__, buffer.user_data, 0, 0);
            } else if (received == 0) {
                msg_sprintf(&kEmptyDatagram, __func__, 0, 0, 0);
            } else {
                msg_sprintf(&kReceiveError, __func__, errno, 0, 0);
            }
        }
    }
}
