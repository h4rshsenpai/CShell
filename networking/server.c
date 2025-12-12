#include "sham.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/stat.h>

static int create_udp(uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); exit(1);}    
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) { perror("bind"); exit(1);}    
    return fd;
}

// Minimal handshake implementation (blocking, naive retransmission)
int sham_server_handshake(int fd, struct sockaddr_in *cli, uint32_t *isn_server, uint32_t *peer_isn, uint16_t rx_window_bytes) {
    struct sham_packet pkt; struct sockaddr_in from;    
    // Wait for SYN
    for(;;){
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        if (pkt.hdr.flags & SHAM_SYN) {
            rudp_logf("RCV SYN SEQ=%u", pkt.hdr.seq_num);
            *peer_isn = pkt.hdr.seq_num;
            *isn_server = (uint32_t) (now_ms() & 0xffffffff);
            // SYN-ACK
            struct sham_packet synack = {0};
            synack.hdr.seq_num = *isn_server;
            synack.hdr.ack_num = *peer_isn + 1;
            synack.hdr.flags = SHAM_SYN | SHAM_ACK;
            synack.hdr.window_size = rx_window_bytes;
            rudp_logf("SND SYN-ACK SEQ=%u ACK=%u", synack.hdr.seq_num, synack.hdr.ack_num);
            sham_sendto(fd, &synack, &from);
            // Expect final ACK
            for(;;){
                ssize_t m = sham_recvfrom(fd, &pkt, &from);
                if (m <= 0) continue;
                if ((pkt.hdr.flags & SHAM_ACK) && pkt.hdr.ack_num == *isn_server + 1) {
                    rudp_logf("RCV ACK FOR SYN");
                    *cli = from;
                    log_addr("Handshake with", &from);
                    return 0;
                }
            }
        }
    }
}

int sham_respond_close(int fd, struct sockaddr_in *peer, uint32_t *seq, uint32_t *ack) {
    struct sham_packet pkt;
    struct sockaddr_in from;
    for(;;){
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        if ((pkt.hdr.flags & SHAM_FIN)) {
            *ack = pkt.hdr.seq_num + 1; // FIN consumes one seq
            // ACK the FIN
            struct sham_packet ackpkt = {0};
            ackpkt.hdr.seq_num = *seq;
            ackpkt.hdr.ack_num = *ack;
            ackpkt.hdr.flags = SHAM_ACK;
            ackpkt.hdr.window_size = SHAM_DATA_SIZE; // advertise space
            sham_sendto(fd, &ackpkt, peer);
            // Send own FIN
            struct sham_packet fin = {0};
            fin.hdr.seq_num = *seq;
            fin.hdr.ack_num = *ack;
            fin.hdr.flags = SHAM_FIN;
            fin.hdr.window_size = SHAM_DATA_SIZE;
            sham_sendto(fd, &fin, peer);
            // Expect final ACK
            for(;;){
                ssize_t m = sham_recvfrom(fd, &pkt, &from);
                if (m <= 0) continue;
                if ((pkt.hdr.flags & SHAM_ACK) && pkt.hdr.ack_num == *seq + 1) {
                    return 0;
                }
            }
        }
    }
}

// After we've already ACKed a peer FIN, send our FIN and wait for final ACK.
static int sham_send_fin_wait_final_ack(int fd, struct sockaddr_in *peer, uint32_t *seq, uint32_t *ack) {
    struct sham_packet fin = {0};
    fin.hdr.seq_num = *seq;
    fin.hdr.ack_num = *ack;
    fin.hdr.flags = SHAM_FIN;
    fin.hdr.window_size = SHAM_DATA_SIZE;
    rudp_logf("SND FIN SEQ=%u", fin.hdr.seq_num);
    sham_sendto(fd, &fin, peer);

    struct sham_packet pkt; struct sockaddr_in from;
    for(;;){
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        if ((pkt.hdr.flags & SHAM_ACK) && pkt.hdr.ack_num == *seq + 1) {
            rudp_logf("RCV ACK=%u", pkt.hdr.ack_num);
            return 0;
        }
        if (pkt.hdr.flags & SHAM_FIN) {
            rudp_logf("RCV FIN SEQ=%u", pkt.hdr.seq_num);
            // be robust in case peer retransmits FIN: ACK it again
            struct sham_packet ackpkt = {0};
            ackpkt.hdr.seq_num = *seq;
            ackpkt.hdr.ack_num = pkt.hdr.seq_num + 1;
            ackpkt.hdr.flags = SHAM_ACK;
            ackpkt.hdr.window_size = SHAM_DATA_SIZE;
            rudp_logf("SND ACK=%u WIN=%u", ackpkt.hdr.ack_num, ackpkt.hdr.window_size);
            sham_sendto(fd, &ackpkt, peer);
        }
    }
}

// Basic receive loop writing to file descriptor (stdout)
int sham_recv_to_file(int fd, struct sockaddr_in *peer, int out_fd, uint32_t expected_seq,
                      uint16_t advertised_window_bytes, int rto_ms, double loss_rate) {
    (void)rto_ms; // server acts mostly reactive
    uint32_t next_expected = expected_seq;
    // very simple buffer for out-of-order: store one packet ahead
    uint8_t ooo_buf[SHAM_DATA_SIZE];
    size_t ooo_len = 0; uint32_t ooo_seq = 0;

    struct sham_packet pkt; struct sockaddr_in from;
    for(;;){
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        // Simulate loss for data packets (no flags) on receive path
        if (loss_rate > 0.0 && pkt.data_len > 0 && (pkt.hdr.flags == 0)) {
            // crude PRNG
            uint32_t r = (uint32_t)(now_ms() * 1103515245 + 12345);
            double v = (double)(r & 0xFFFF) / 65535.0;
            if (v < loss_rate) {
                // drop (no ACK sent)
                rudp_logf("DROP DATA SEQ=%u", pkt.hdr.seq_num);
                continue;
            }
        }
        if (pkt.hdr.flags & SHAM_FIN) {
            // push ACK and return to let caller close
            struct sham_packet ack = {0};
            ack.hdr.seq_num = next_expected; // arbitrary
            ack.hdr.ack_num = pkt.hdr.seq_num + 1;
            ack.hdr.flags = SHAM_ACK;
            // available buffer = advertised capacity - currently buffered OOO
            uint32_t avail = 0;
            if (advertised_window_bytes > ooo_len) avail = advertised_window_bytes - (uint32_t)ooo_len;
            ack.hdr.window_size = (uint16_t)avail;
            rudp_logf("RCV FIN SEQ=%u", pkt.hdr.seq_num);
            rudp_logf("SND ACK=%u WIN=%u", ack.hdr.ack_num, ack.hdr.window_size);
            sham_sendto(fd, &ack, peer);
            return 0;
        }
        if (pkt.data_len == 0 && (pkt.hdr.flags & SHAM_ACK)) {
            rudp_logf("RCV ACK=%u", pkt.hdr.ack_num);
            continue; // ignore pure ACKs on server receive path
        }
        if (pkt.hdr.seq_num == next_expected) {
            // in-order
            if (pkt.data_len > 0) {
                rudp_logf("RCV DATA SEQ=%u LEN=%zu", pkt.hdr.seq_num, pkt.data_len);
                write(out_fd, pkt.data, pkt.data_len);
            }
            next_expected += pkt.data_len;
            // Consume buffered if contiguous
            if (ooo_len > 0 && ooo_seq == next_expected) {
                write(out_fd, ooo_buf, ooo_len);
                next_expected += ooo_len; ooo_len = 0; ooo_seq = 0;
            }
        } else if (pkt.hdr.seq_num > next_expected) {
            // buffer one
            if (ooo_len == 0 && pkt.data_len <= SHAM_DATA_SIZE) {
                memcpy(ooo_buf, pkt.data, pkt.data_len);
                ooo_len = pkt.data_len; ooo_seq = pkt.hdr.seq_num;
            }
        } // else duplicate; ignore

        // send cumulative ACK with current available buffer space
        struct sham_packet ack = {0};
        ack.hdr.seq_num = 0; // not used here
        ack.hdr.ack_num = next_expected;
        ack.hdr.flags = SHAM_ACK;
        uint32_t avail = 0;
        if (advertised_window_bytes > ooo_len) avail = advertised_window_bytes - (uint32_t)ooo_len;
        ack.hdr.window_size = (uint16_t)avail;
        rudp_logf("SND ACK=%u WIN=%u", ack.hdr.ack_num, ack.hdr.window_size);
        sham_sendto(fd, &ack, peer);
    }
}

// removed older wrapper version of sham_chat_server; see full implementation below

int main(int argc, char **argv){
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <port> [--chat] [loss_rate]\n", argv[0]);
        return 1;
    }
    uint16_t port = (uint16_t)atoi(argv[1]);
    int chat_mode = 0;
    double loss_rate = 0.0;
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--chat") == 0) chat_mode = 1;
        else loss_rate = atof(argv[i]);
    }
    rudp_log_init("server");
    int fd = create_udp(port);
    fprintf(stderr, "Server listening on %u\n", port);

    struct sockaddr_in client = {0};
    uint32_t isn_srv=0, peer_isn=0;
    sham_server_handshake(fd, &client, &isn_srv, &peer_isn, SHAM_DATA_SIZE*10);

    if (chat_mode) {
        // Chat: bi-directional using select
        sham_chat_server(fd, &client, peer_isn + 1, SHAM_DEFAULT_WIN_PKTS, SHAM_DEFAULT_RTO_MS, loss_rate);
    } else {
        // File transfer: receive with name header then print MD5 after close
        sham_server_recv_file_with_header(fd, &client, peer_isn + 1, SHAM_DATA_SIZE*10, SHAM_DEFAULT_RTO_MS, loss_rate);
    }

    close(fd);
    return 0;
}

int sham_server_recv_file_with_header(int fd, struct sockaddr_in *peer, uint32_t expected_seq,
                      uint16_t advertised_window_bytes, int rto_ms, double loss_rate) {
    // First read a line like FNAME:<name>\n then save subsequent bytes to that file
    char namebuf[256]; size_t name_len = 0; int got_name = 0;
    char outpath[512]; int out_fd = -1;
    uint32_t next_expected = expected_seq;
    uint8_t ooo_buf[SHAM_DATA_SIZE]; size_t ooo_len = 0; uint32_t ooo_seq = 0;

    struct sham_packet pkt; struct sockaddr_in from;
    while (!got_name) {
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        if (loss_rate > 0.0 && pkt.data_len > 0 && (pkt.hdr.flags == 0)) {
            uint32_t r = (uint32_t)(now_ms() * 1103515245 + 12345);
            double v = (double)(r & 0xFFFF) / 65535.0;
            if (v < loss_rate) continue;
        }
        if (pkt.hdr.flags & SHAM_FIN) {
            // Unexpected FIN before name; ACK and return
            struct sham_packet ack = {0};
            ack.hdr.seq_num = next_expected;
            ack.hdr.ack_num = pkt.hdr.seq_num + 1;
            ack.hdr.flags = SHAM_ACK;
            ack.hdr.window_size = SHAM_DATA_SIZE * 10;
            sham_sendto(fd, &ack, peer);
            return -1;
        }
        if (pkt.hdr.seq_num != next_expected) {
            // out of order before name: buffer one and continue
            if (pkt.hdr.seq_num > next_expected && ooo_len == 0) {
                memcpy(ooo_buf, pkt.data, pkt.data_len);
                ooo_len = pkt.data_len; ooo_seq = pkt.hdr.seq_num;
            }
        } else {
            // parse data until newline
            for (size_t i = 0; i < pkt.data_len && name_len < sizeof(namebuf)-1; ++i) {
                char c = (char)pkt.data[i];
                namebuf[name_len++] = c;
                if (c == '\n') { got_name = 1; break; }
            }
            next_expected += pkt.data_len;
        }
        // cumulative ACK
        struct sham_packet ack = {0};
        ack.hdr.flags = SHAM_ACK;
        ack.hdr.ack_num = next_expected;
        ack.hdr.window_size = advertised_window_bytes;
        sham_sendto(fd, &ack, peer);
    }
    namebuf[name_len] = '\0';
    // Expect prefix FNAME:
    const char *prefix = "FNAME:";
    if (strncmp(namebuf, prefix, 6) != 0) return -1;
    // Strip prefix and trailing \n
    char *fname = namebuf + 6;
    char *nl = strchr(fname, '\n'); if (nl) *nl = '\0';
    snprintf(outpath, sizeof(outpath), "%s", fname);
    out_fd = open(outpath, O_CREAT|O_TRUNC|O_WRONLY, 0644);
    if (out_fd < 0) { perror("open out"); return -1; }

    // Now receive rest of file and write to out_fd (reuse recv_to_file semantics)
    // For simplicity, just call base receiver starting at current next_expected
    int rc = sham_recv_to_file(fd, peer, out_fd, next_expected, advertised_window_bytes, rto_ms, loss_rate);
    close(out_fd);
    // Finish close (send our FIN, wait final ACK)
    uint32_t seq = next_expected; uint32_t ack = 0;
    sham_send_fin_wait_final_ack(fd, peer, &seq, &ack);
    if (rc == 0) {
        // After connection closed, compute and print MD5
        char hex[33];
        if (compute_md5_hex(outpath, hex) == 0) {
            printf("MD5: %s\n", hex);
            fflush(stdout);
        }
    }
    return rc;
}

int sham_chat_server(int fd, struct sockaddr_in *peer, uint32_t start_seq, int win_pkts, int rto_ms, double loss_rate) {
    (void)win_pkts; (void)rto_ms;
    uint32_t seq = start_seq; uint32_t base = start_seq;
    char inbuf[SHAM_DATA_SIZE];
    struct sham_packet pkt; struct sockaddr_in from;
    for(;;){
        fd_set rfds; FD_ZERO(&rfds); FD_SET(0, &rfds); FD_SET(fd, &rfds);
        int maxfd = fd;
        int rv = select(maxfd+1, &rfds, NULL, NULL, NULL);
        if (rv < 0) { if (errno == EINTR) continue; perror("select"); break; }
        if (FD_ISSET(0, &rfds)) {
            ssize_t n = read(STDIN_FILENO, inbuf, sizeof(inbuf));
            if (n <= 0) break;
            if (n >= 6 && memcmp(inbuf, "/quit\n", 6) == 0) {
                uint32_t ack = 0; sham_respond_close(fd, peer, &seq, &ack); break;
            }
            struct sham_packet p = {0};
            p.hdr.seq_num = seq;
            p.hdr.flags = 0; p.data_len = n;
            memcpy(p.data, inbuf, n);
            sham_sendto(fd, &p, peer);
            seq += n;
        }
        if (FD_ISSET(fd, &rfds)) {
            ssize_t m = sham_recvfrom(fd, &pkt, &from);
            if (m <= 0) continue;
            if (loss_rate > 0.0 && pkt.data_len > 0 && (pkt.hdr.flags == 0)) {
                uint32_t r = (uint32_t)(now_ms() * 1103515245 + 12345);
                double v = (double)(r & 0xFFFF) / 65535.0;
                if (v < loss_rate) continue;
            }
            if (pkt.hdr.flags & SHAM_ACK) {
                if (pkt.hdr.ack_num > base) base = pkt.hdr.ack_num;
            } else if (pkt.data_len > 0) {
                write(STDOUT_FILENO, pkt.data, pkt.data_len);
                struct sham_packet ack = {0};
                ack.hdr.flags = SHAM_ACK;
                ack.hdr.ack_num = pkt.hdr.seq_num + pkt.data_len;
                ack.hdr.window_size = SHAM_DATA_SIZE * 10;
                sham_sendto(fd, &ack, peer);
            } else if (pkt.hdr.flags & SHAM_FIN) {
                uint32_t ackn = pkt.hdr.seq_num + 1; uint32_t myseq = seq;
                struct sham_packet ackp = {0};
                ackp.hdr.flags = SHAM_ACK; ackp.hdr.ack_num = ackn; ackp.hdr.seq_num = myseq;
                sham_sendto(fd, &ackp, peer);
                struct sham_packet fin = {0};
                fin.hdr.flags = SHAM_FIN; fin.hdr.seq_num = myseq; fin.hdr.ack_num = ackn;
                sham_sendto(fd, &fin, peer);
                // Wait final ACK
                while (1) {
                    ssize_t t = sham_recvfrom(fd, &pkt, &from);
                    if (t > 0 && (pkt.hdr.flags & SHAM_ACK) && pkt.hdr.ack_num == myseq + 1) break;
                }
                return 0;
            }
        }
    }
    return 0;
}
