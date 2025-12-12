#ifndef SHAM_H
#define SHAM_H

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>

#define SHAM_DATA_SIZE 1024

// Flags
#define SHAM_SYN 0x1
#define SHAM_ACK 0x2
#define SHAM_FIN 0x4

// Defaults
#define SHAM_DEFAULT_RTO_MS 500
#define SHAM_DEFAULT_WIN_PKTS 10

#pragma pack(push, 1)
struct sham_header {
    uint32_t seq_num;      // byte-stream number of first byte in data
    uint32_t ack_num;      // next expected byte
    uint16_t flags;        // SYN/ACK/FIN
    uint16_t window_size;  // flow control (bytes willing to accept)
};
#pragma pack(pop)

struct sham_packet {
    struct sham_header hdr;
    uint8_t data[SHAM_DATA_SIZE];
    size_t data_len; // not serialized; helper for local use
};

// Utility
uint64_t now_ms();
int set_socket_timeout(int fd, int recv_timeout_ms);
void log_addr(const char *prefix, const struct sockaddr_in *addr);
int compute_md5_hex(const char *filepath, char out_hex33[33]);

// Verbose logging (enabled when RUDP_LOG=1)
void rudp_log_init(const char *role); // role: "server" or "client"
void rudp_logf(const char *fmt, ...);

// Serialize/deserialize
size_t sham_serialize(uint8_t *buf, size_t bufcap, const struct sham_packet *pkt);
int sham_parse(struct sham_packet *out, const uint8_t *buf, size_t len);

// Send/recv convenience
ssize_t sham_sendto(int fd, const struct sham_packet *pkt, const struct sockaddr_in *addr);
ssize_t sham_recvfrom(int fd, struct sham_packet *out, struct sockaddr_in *addr);

// Handshake helpers
int sham_client_handshake(int fd, struct sockaddr_in *srv, uint32_t *isn_client, uint32_t *isn_server, uint16_t rx_window_bytes);
int sham_server_handshake(int fd, struct sockaddr_in *cli, uint32_t *isn_server, uint32_t *peer_isn, uint16_t rx_window_bytes);

// Termination
int sham_initiate_close(int fd, struct sockaddr_in *peer, uint32_t *seq, uint32_t *ack);
int sham_respond_close(int fd, struct sockaddr_in *peer, uint32_t *seq, uint32_t *ack);

// File transfer
int sham_send_file(int fd, struct sockaddr_in *peer, int file_fd, uint32_t start_seq, uint32_t *final_seq,
                   int win_pkts, int rto_ms);
int sham_recv_to_file(int fd, struct sockaddr_in *peer, int out_fd, uint32_t expected_seq,
                      uint16_t advertised_window_bytes, int rto_ms, double loss_rate);
// Server helper: receive file where first bytes are a header line "FNAME:<name>\n" preceding content.
int sham_server_recv_file_with_header(int fd, struct sockaddr_in *peer, uint32_t expected_seq,
                      uint16_t advertised_window_bytes, int rto_ms, double loss_rate);

// Chat
int sham_chat_client(int fd, struct sockaddr_in *peer, uint32_t start_seq, int win_pkts, int rto_ms, double loss_rate);
int sham_chat_server(int fd, struct sockaddr_in *peer, uint32_t start_seq, int win_pkts, int rto_ms, double loss_rate);

#endif
