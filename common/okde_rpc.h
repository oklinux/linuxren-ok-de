#ifndef OKDE_RPC_H
#define OKDE_RPC_H

#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OKDE_MAX_FRAME (8u * 1024u * 1024u)

static inline int okde_write_all(int fd, const void *buf, size_t n)
{
    const unsigned char *p = buf;
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static inline int okde_read_all(int fd, void *buf, size_t n)
{
    unsigned char *p = buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r == 0) return -1;
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static inline int okde_write_frame(int fd, const char *json, size_t len)
{
    uint32_t be = htonl((uint32_t)len);
    if (okde_write_all(fd, &be, 4) != 0) return -1;
    return okde_write_all(fd, json, len);
}

static inline int okde_read_frame(int fd, char **out, size_t *out_len)
{
    uint32_t be = 0;
    if (okde_read_all(fd, &be, 4) != 0) return -1;
    uint32_t len = ntohl(be);
    if (len == 0 || len > OKDE_MAX_FRAME) return -1;
    char *buf = malloc((size_t)len + 1);
    if (!buf) return -1;
    if (okde_read_all(fd, buf, len) != 0) {
        free(buf);
        return -1;
    }
    buf[len] = '\0';
    *out = buf;
    if (out_len) *out_len = len;
    return 0;
}

#endif