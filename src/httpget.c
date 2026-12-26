/*
 * httpget.c - minimal HTTP/1.0 static downloader for Feather Linux
 *
 * BusyBox 1.30's wget in Ubuntu 22.04 crashes on this build, so Feather ships
 * its own tiny static client.  Usage:
 *     httpget http://host[:port]/path [outfile]
 * Body goes to stdout (or outfile); the HTTP status line is printed to stderr.
 * HTTP (not HTTPS) only; relies on Connection: close and reads until EOF.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int write_all(int fd, const char *b, size_t n)
{
    while (n > 0) {
        ssize_t r = write(fd, b, n);
        if (r <= 0) return -1;
        b += r; n -= (size_t)r;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: httpget http://host[:port]/path [outfile]\n");
        return 2;
    }
    const char *url = argv[1];
    if (strncmp(url, "http://", 7) != 0) {
        fprintf(stderr, "httpget: only http:// URLs are supported\n");
        return 2;
    }
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    size_t hl = slash ? (size_t)(slash - p) : strlen(p);
    char host[256];
    if (hl == 0 || hl >= sizeof host) { fprintf(stderr, "httpget: bad URL\n"); return 2; }
    memcpy(host, p, hl); host[hl] = 0;
    const char *path = slash ? slash : "/";

    int port = 80;
    char *colon = strrchr(host, ':');
    if (colon) { port = atoi(colon + 1); *colon = 0; }
    if (port <= 0 || port > 65535) { fprintf(stderr, "httpget: bad port\n"); return 2; }

    char portstr[16];
    snprintf(portstr, sizeof portstr, "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int e = getaddrinfo(host, portstr, &hints, &res);
    if (e != 0 || !res) {
        fprintf(stderr, "httpget: cannot resolve %s: %s\n", host, gai_strerror(e));
        return 1;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { 10, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        fprintf(stderr, "httpget: connect %s:%d failed: %s\n", host, port, strerror(errno));
        return 1;
    }

    char req[1100];
    int rl = snprintf(req, sizeof req,
                      "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: feather-httpget/0.1\r\n"
                      "Connection: close\r\n\r\n", path, host);
    if (rl <= 0 || write_all(fd, req, (size_t)rl) != 0) {
        fprintf(stderr, "httpget: send failed\n");
        close(fd);
        return 1;
    }

    FILE *out = stdout;
    if (argc >= 3) {
        out = fopen(argv[2], "wb");
        if (!out) { fprintf(stderr, "httpget: cannot open %s: %s\n", argv[2], strerror(errno)); close(fd); return 1; }
    }

    char hdr[4096];
    int hl2 = 0, hdr_done = 0;
    char status[128] = "";
    int sl = 0, in_status = 1;
    ssize_t n;
    char buf[4096];
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (!hdr_done) {
                if (in_status) {
                    if (buf[i] == '\n') { in_status = 0; status[sl] = 0; }
                    else if (buf[i] != '\r' && sl < (int)sizeof status - 1) status[sl++] = buf[i];
                }
                if (hl2 < (int)sizeof hdr) hdr[hl2++] = buf[i];
                if (hl2 >= 4 && !memcmp(hdr + hl2 - 4, "\r\n\r\n", 4)) hdr_done = 1;
            } else {
                fputc(buf[i], out);
            }
        }
    }
    if (out != stdout) fclose(out);
    close(fd);
    fprintf(stderr, "httpget: %s\n", status[0] ? status : "(no response)");
    return (strstr(status, " 200 ") || strstr(status, " 200\r")) ? 0 : 1;
}