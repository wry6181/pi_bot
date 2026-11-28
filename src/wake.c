#define _GNU_SOURCE

#include "wake.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAGIC_PACKET_SIZE (6 + 16 * 6)

static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool parse_mac(const char *text, unsigned char mac[6]) {
    size_t length = strlen(text);

    if (length == 17) {
        for (int i = 0; i < 6; i++) {
            int high = hex_value(text[i * 3]);
            int low = hex_value(text[i * 3 + 1]);

            if (high < 0 || low < 0) {
                return false;
            }
            if (i < 5 && text[i * 3 + 2] != ':' && text[i * 3 + 2] != '-') {
                return false;
            }

            mac[i] = (unsigned char)((high << 4) | low);
        }
        return true;
    }

    if (length == 12) {
        for (int i = 0; i < 6; i++) {
            int high = hex_value(text[i * 2]);
            int low = hex_value(text[i * 2 + 1]);

            if (high < 0 || low < 0) {
                return false;
            }

            mac[i] = (unsigned char)((high << 4) | low);
        }
        return true;
    }

    return false;
}

static bool send_packet(
    const unsigned char packet[MAGIC_PACKET_SIZE],
    const char *broadcast,
    unsigned short port
) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    if (fd < 0) {
        return false;
    }

    int enabled = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enabled, sizeof(enabled));

    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
    };

    if (inet_pton(AF_INET, broadcast, &address.sin_addr) != 1) {
        close(fd);
        return false;
    }

    ssize_t sent = sendto(
        fd,
        packet,
        MAGIC_PACKET_SIZE,
        0,
        (struct sockaddr *)&address,
        sizeof(address)
    );

    close(fd);
    return sent == MAGIC_PACKET_SIZE;
}

bool wake_on_lan(const char *mac_text, const char *broadcast) {
    unsigned char mac[6];

    if (!parse_mac(mac_text, mac)) {
        return false;
    }

    unsigned char packet[MAGIC_PACKET_SIZE];
    memset(packet, 0xff, 6);

    for (int i = 0; i < 16; i++) {
        memcpy(packet + 6 + i * 6, mac, 6);
    }

    bool sent = false;

    if (send_packet(packet, broadcast, 9)) {
        sent = true;
    }
    if (send_packet(packet, broadcast, 7)) {
        sent = true;
    }
    if (send_packet(packet, "255.255.255.255", 9)) {
        sent = true;
    }
    if (send_packet(packet, "255.255.255.255", 7)) {
        sent = true;
    }

    return sent;
}

bool tcp_reachable(const char *target, unsigned short port) {
    const char *host = strrchr(target, '@');
    host = host ? host + 1 : target;

    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", port);

    struct addrinfo hints = {
        .ai_family = AF_INET,
        .ai_socktype = SOCK_STREAM,
    };
    struct addrinfo *result = NULL;

    if (getaddrinfo(host, port_text, &hints, &result) != 0) {
        return false;
    }

    bool reachable = false;

    for (struct addrinfo *entry = result; entry && !reachable; entry = entry->ai_next) {
        int fd = socket(
            entry->ai_family,
            entry->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
            entry->ai_protocol
        );

        if (fd < 0) {
            continue;
        }

        int connected = connect(fd, entry->ai_addr, entry->ai_addrlen);

        if (connected == 0) {
            reachable = true;
        } else if (errno == EINPROGRESS) {
            struct pollfd pfd = {
                .fd = fd,
                .events = POLLOUT,
            };

            if (poll(&pfd, 1, 2000) > 0) {
                int error = 0;
                socklen_t length = sizeof(error);

                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0) {
                    reachable = true;
                }
            }
        }

        close(fd);
    }

    freeaddrinfo(result);
    return reachable;
}
