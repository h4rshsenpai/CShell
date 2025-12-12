#include "sham.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <openssl/md5.h>
#include <sys/time.h>
#include <stdarg.h>
#include <stdlib.h>

uint64_t now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
}

int set_socket_timeout(int fd, int recv_timeout_ms) {
    struct timeval tv;
    tv.tv_sec = recv_timeout_ms / 1000;
    tv.tv_usec = (recv_timeout_ms % 1000) * 1000;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) return -1;
    return 0;
}

void log_addr(const char *prefix, const struct sockaddr_in *addr) {
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip));
    fprintf(stderr, "%s %s:%d\n", prefix, ip, ntohs(addr->sin_port));
}

size_t sham_serialize(uint8_t *buf, size_t bufcap, const struct sham_packet *pkt) {
    if (bufcap < sizeof(struct sham_header) + pkt->data_len) return 0;
    struct sham_header net;
    net.seq_num = htonl(pkt->hdr.seq_num);
    net.ack_num = htonl(pkt->hdr.ack_num);
    net.flags = htons(pkt->hdr.flags);
    net.window_size = htons(pkt->hdr.window_size);
    memcpy(buf, &net, sizeof(net));
    memcpy(buf + sizeof(net), pkt->data, pkt->data_len);
    return sizeof(net) + pkt->data_len;
}

int sham_parse(struct sham_packet *out, const uint8_t *buf, size_t len) {
    if (len < sizeof(struct sham_header)) return -1;
    struct sham_header net;
    memcpy(&net, buf, sizeof(net));
    out->hdr.seq_num = ntohl(net.seq_num);
    out->hdr.ack_num = ntohl(net.ack_num);
    out->hdr.flags = ntohs(net.flags);
    out->hdr.window_size = ntohs(net.window_size);
    out->data_len = len - sizeof(struct sham_header);
    if (out->data_len > 0) memcpy(out->data, buf + sizeof(struct sham_header), out->data_len);
    return 0;
}

ssize_t sham_sendto(int fd, const struct sham_packet *pkt, const struct sockaddr_in *addr) {
    uint8_t buf[sizeof(struct sham_header) + SHAM_DATA_SIZE];
    size_t len = sham_serialize(buf, sizeof(buf), pkt);
    if (len == 0) return -1;
    return sendto(fd, buf, len, 0, (const struct sockaddr*)addr, sizeof(*addr));
}

ssize_t sham_recvfrom(int fd, struct sham_packet *out, struct sockaddr_in *addr) {
    uint8_t buf[sizeof(struct sham_header) + SHAM_DATA_SIZE];
    socklen_t alen = sizeof(*addr);
    ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr*)addr, &alen);
    if (n <= 0) return n;
    if (sham_parse(out, buf, n) < 0) return -1;
    return n;
}

int compute_md5_hex(const char *filepath, char out_hex33[33]) {
    unsigned char digest[MD5_DIGEST_LENGTH];
    MD5_CTX ctx;
    unsigned char buf[4096];
    int fd = open(filepath, O_RDONLY);
    if (fd < 0) return -1;
    MD5_Init(&ctx);
    while (1) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) { close(fd); return -1; }
        if (n == 0) break;
        MD5_Update(&ctx, buf, (size_t)n);
    }
    close(fd);
    MD5_Final(digest, &ctx);
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < MD5_DIGEST_LENGTH; ++i) {
        out_hex33[i*2] = hex[(digest[i] >> 4) & 0xF];
        out_hex33[i*2+1] = hex[digest[i] & 0xF];
    }
    out_hex33[32] = '\0';
    return 0;
}

// --- Logging ---
static FILE *g_log = NULL;
void rudp_log_init(const char *role) {
    const char *env = getenv("RUDP_LOG");
    if (!env || strcmp(env, "1") != 0) return;
    const char *fname = strcmp(role, "server") == 0 ? "server_log.txt" : "client_log.txt";
    g_log = fopen(fname, "a");
}

void rudp_logf(const char *fmt, ...) {
    if (!g_log) return;
    struct timeval tv; gettimeofday(&tv, NULL);
    time_t cur = tv.tv_sec; char tb[32];
    strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", localtime(&cur));
    fprintf(g_log, "[%s.%06ld] [LOG] ", tb, (long)tv.tv_usec);
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}
