#include "sham.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/select.h>

static int create_udp(){
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); exit(1);}    
    return fd;
}

int sham_client_handshake(int fd, struct sockaddr_in *srv, uint32_t *isn_client, uint32_t *isn_server, uint16_t rx_window_bytes) {
    *isn_client = (uint32_t)(now_ms() & 0xffffffff);
    struct sham_packet syn = {0};
    syn.hdr.seq_num = *isn_client;
    syn.hdr.ack_num = 0;
    syn.hdr.flags = SHAM_SYN;
    syn.hdr.window_size = rx_window_bytes;
    rudp_logf("SND SYN SEQ=%u", syn.hdr.seq_num);
    sham_sendto(fd, &syn, srv);

    struct sham_packet pkt; struct sockaddr_in from;
    for(;;){
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        if ((pkt.hdr.flags & (SHAM_SYN|SHAM_ACK)) == (SHAM_SYN|SHAM_ACK) && pkt.hdr.ack_num == *isn_client + 1) {
            *isn_server = pkt.hdr.seq_num;
            struct sham_packet ack = {0};
            ack.hdr.seq_num = *isn_client + 1;
            ack.hdr.ack_num = *isn_server + 1;
            ack.hdr.flags = SHAM_ACK;
            ack.hdr.window_size = rx_window_bytes;
            rudp_logf("RCV SYN-ACK SEQ=%u ACK=%u", pkt.hdr.seq_num, pkt.hdr.ack_num);
            rudp_logf("SND ACK=%u WIN=%u", ack.hdr.ack_num, ack.hdr.window_size);
            sham_sendto(fd, &ack, srv);
            return 0;
        }
    }
}

int sham_initiate_close(int fd, struct sockaddr_in *peer, uint32_t *seq, uint32_t *ack){
    struct sham_packet fin = {0};
    fin.hdr.seq_num = *seq;
    fin.hdr.ack_num = *ack;
    fin.hdr.flags = SHAM_FIN;
    fin.hdr.window_size = SHAM_DATA_SIZE;
    rudp_logf("SND FIN SEQ=%u", fin.hdr.seq_num);
    sham_sendto(fd, &fin, peer);

    struct sham_packet pkt; struct sockaddr_in from;
    int got_ack = 0;
    for(;;){
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n <= 0) continue;
        if (!got_ack && (pkt.hdr.flags & SHAM_ACK) && pkt.hdr.ack_num == *seq + 1) {
            rudp_logf("RCV ACK=%u", pkt.hdr.ack_num);
            got_ack = 1;
        } else if (pkt.hdr.flags & SHAM_FIN) {
            // respond final ACK
            struct sham_packet ackpkt = {0};
            ackpkt.hdr.seq_num = *seq + 1;
            ackpkt.hdr.ack_num = pkt.hdr.seq_num + 1;
            ackpkt.hdr.flags = SHAM_ACK;
            ackpkt.hdr.window_size = SHAM_DATA_SIZE;
            rudp_logf("RCV FIN SEQ=%u", pkt.hdr.seq_num);
            rudp_logf("SND ACK=%u WIN=%u", ackpkt.hdr.ack_num, ackpkt.hdr.window_size);
            sham_sendto(fd, &ackpkt, peer);
            return 0;
        }
    }
}

// Sender with sliding window & RTO
int sham_send_file(int fd, struct sockaddr_in *peer, int file_fd, uint32_t start_seq, uint32_t *final_seq,
                   int win_pkts, int rto_ms) {
    uint32_t base = start_seq; // first unacked byte
    uint32_t next_seq = start_seq; // next byte to send
    size_t pkt_size = SHAM_DATA_SIZE;
    // Flow control: track peer advertised window in bytes (default large)
    uint32_t peer_adv_win = SHAM_DATA_SIZE * win_pkts;

    // ring buffers
    size_t max_inflight = win_pkts;
    uint8_t payloads[64][SHAM_DATA_SIZE]; // capacity cap
    size_t paylen[64] = {0};
    uint32_t payseq[64] = {0};
    uint64_t sent_at[64] = {0};

    if (max_inflight > 64) max_inflight = 64;

    int eof = 0; ssize_t rn;
    while (1) {
        // Fill window respecting both sender's sliding window and receiver's advertised window (bytes)
        while (!eof) {
            uint32_t in_flight_bytes = next_seq - base;
            if ((next_seq - base) / pkt_size >= max_inflight) break; // sender window (packets)
            if (in_flight_bytes >= peer_adv_win) break; // receiver flow control (bytes)
            rn = read(file_fd, payloads[(next_seq/pkt_size)%64], pkt_size);
            if (rn < 0) { perror("read"); return -1; }
            if (rn == 0) { eof = 1; break; }
            // If this chunk would exceed peer's window, defer until we get more window
            uint32_t will_send_bytes = (uint32_t)rn;
            if (in_flight_bytes + will_send_bytes > peer_adv_win) {
                // push back by seeking back; if non-seekable, store but don't send yet.
                lseek(file_fd, -((off_t)rn), SEEK_CUR);
                break;
            }
            size_t idx = (next_seq / pkt_size) % 64;
            paylen[idx] = (size_t)rn;
            payseq[idx] = next_seq;
            struct sham_packet p = {0};
            p.hdr.seq_num = next_seq;
            p.hdr.ack_num = 0;
            p.hdr.flags = 0;
            p.hdr.window_size = SHAM_DATA_SIZE * win_pkts;
            memcpy(p.data, payloads[idx], rn);
            p.data_len = rn;
            rudp_logf("SND DATA SEQ=%u LEN=%zu", p.hdr.seq_num, p.data_len);
            sham_sendto(fd, &p, peer);
            sent_at[idx] = now_ms();
            next_seq += rn;
        }

        // Wait for ACK or timeout
        set_socket_timeout(fd, 50); // short poll
        struct sham_packet pkt; struct sockaddr_in from;
        ssize_t n = sham_recvfrom(fd, &pkt, &from);
        if (n > 0 && (pkt.hdr.flags & SHAM_ACK)) {
            if (pkt.hdr.ack_num > base) {
                base = pkt.hdr.ack_num; // cumulative
            }
            // Update peer advertised window (bytes)
            peer_adv_win = pkt.hdr.window_size;
            rudp_logf("RCV ACK=%u", pkt.hdr.ack_num);
            rudp_logf("FLOW WIN UPDATE=%u", peer_adv_win);
            if (eof && base == next_seq) break; // all acked
        }

        // Check timeouts for each unacked packet
        for (size_t off = 0; off < (next_seq - base + pkt_size - 1)/pkt_size; ++off) {
            uint32_t seq = base + off * pkt_size;
            size_t idx = (seq / pkt_size) % 64;
            if (paylen[idx] == 0) continue; // nothing stored
            if (seq + paylen[idx] <= base) continue; // already cumulatively acked
            if ((int)(now_ms() - sent_at[idx]) >= rto_ms) {
                rudp_logf("TIMEOUT SEQ=%u", payseq[idx]);
                struct sham_packet p = {0};
                p.hdr.seq_num = payseq[idx];
                p.hdr.flags = 0;
                p.hdr.window_size = SHAM_DATA_SIZE * win_pkts;
                memcpy(p.data, payloads[idx], paylen[idx]);
                p.data_len = paylen[idx];
                rudp_logf("RETX DATA SEQ=%u LEN=%zu", p.hdr.seq_num, p.data_len);
                sham_sendto(fd, &p, peer);
                sent_at[idx] = now_ms();
            }
        }

        if (eof && base == next_seq) break;
    }

    *final_seq = next_seq;
    return 0;
}

int sham_chat_client(int fd, struct sockaddr_in *peer, uint32_t start_seq, int win_pkts, int rto_ms, double loss_rate) {
    uint32_t seq = start_seq; uint32_t base = start_seq;
    char inbuf[SHAM_DATA_SIZE];
    struct sham_packet pkt; struct sockaddr_in from;
    // Pending queue for up to 16 outstanding messages
    #define PENDING_MAX 16
    uint32_t p_seq[PENDING_MAX] = {0};
    size_t   p_len[PENDING_MAX] = {0};
    uint8_t  p_buf[PENDING_MAX][SHAM_DATA_SIZE];
    uint64_t p_sent[PENDING_MAX] = {0};
    int      p_used[PENDING_MAX] = {0};
    int quitting = 0;
    int stdin_eof = 0;

    while (1) {
    fd_set rfds; FD_ZERO(&rfds); if(!stdin_eof) FD_SET(0, &rfds); FD_SET(fd, &rfds);
        struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 100000; // 100ms
    int rv = select(fd+1, &rfds, NULL, NULL, &tv);
        if (rv < 0) { if (errno == EINTR) continue; perror("select"); break; }

        if (rv == 0) {
            // timeout: check retransmissions
            uint64_t now = now_ms();
            for (int i = 0; i < PENDING_MAX; ++i) if (p_used[i]) {
                if ((int)(now - p_sent[i]) >= rto_ms) {
                    struct sham_packet p = {0};
                    p.hdr.seq_num = p_seq[i];
                    p.data_len = p_len[i]; memcpy(p.data, p_buf[i], p_len[i]);
                    sham_sendto(fd, &p, peer);
                    p_sent[i] = now_ms();
                }
            }
            // If quitting and all pending acked, proceed to FIN
            if (quitting) {
                int any = 0; for (int i = 0; i < PENDING_MAX; ++i) if (p_used[i]) { any = 1; break; }
                if (!any && base == seq) {
                    uint32_t ack = 0; sham_initiate_close(fd, peer, &seq, &ack); break;
                }
            }
        }

        if (!stdin_eof && FD_ISSET(0, &rfds)) {
            ssize_t n = read(STDIN_FILENO, inbuf, sizeof(inbuf));
            if (n <= 0) { stdin_eof = 1; quitting = 1; goto after_stdin; }
            // Detect /quit anywhere in buffer and truncate send before it
            if (n >= 6) {
                for (ssize_t i = 0; i <= n - 6; ++i) {
                    if (memcmp(&inbuf[i], "/quit\n", 6) == 0) { n = i; quitting = 1; break; }
                }
            }
            if (n == 0) { goto after_stdin; }
            // find a slot
            int slot = -1; for (int i = 0; i < PENDING_MAX; ++i) if (!p_used[i]) { slot = i; break; }
            if (slot == -1) {
                // backpressure: drop oldest by forcing immediate retransmit later; simple approach: reuse slot 0
                slot = 0;
            }
            p_used[slot] = 1; p_seq[slot] = seq; p_len[slot] = (size_t)n; memcpy(p_buf[slot], inbuf, n);
            struct sham_packet p = {0};
            p.hdr.seq_num = seq; p.data_len = n; memcpy(p.data, inbuf, n);
            rudp_logf("SND DATA SEQ=%u LEN=%zu", p.hdr.seq_num, p.data_len);
            sham_sendto(fd, &p, peer);
            p_sent[slot] = now_ms();
            seq += n;
        after_stdin: ;
        }

        if (FD_ISSET(fd, &rfds)) {
            ssize_t m = sham_recvfrom(fd, &pkt, &from);
            if (m <= 0) continue;
            if (loss_rate > 0.0 && pkt.data_len > 0 && (pkt.hdr.flags == 0)) {
                uint32_t r = (uint32_t)(now_ms() * 1103515245 + 12345);
                double v = (double)(r & 0xFFFF) / 65535.0;
                if (v < loss_rate) { rudp_logf("DROP DATA SEQ=%u", pkt.hdr.seq_num); continue; }
            }
            if ((pkt.hdr.flags & SHAM_ACK)) {
                if (pkt.hdr.ack_num > base) base = pkt.hdr.ack_num;
                // mark acked pending
                for (int i = 0; i < PENDING_MAX; ++i) if (p_used[i]) {
                    uint32_t end = p_seq[i] + (uint32_t)p_len[i];
                    if (end <= pkt.hdr.ack_num) p_used[i] = 0;
                }
                rudp_logf("RCV ACK=%u", pkt.hdr.ack_num);
                if (quitting) {
                    int any = 0; for (int i = 0; i < PENDING_MAX; ++i) if (p_used[i]) { any = 1; break; }
                    if (!any && base == seq) {
                        uint32_t ack = 0; sham_initiate_close(fd, peer, &seq, &ack); break;
                    }
                }
            } else if (pkt.data_len > 0) {
                write(STDOUT_FILENO, pkt.data, pkt.data_len);
                struct sham_packet ack = {0};
                ack.hdr.flags = SHAM_ACK;
                ack.hdr.ack_num = pkt.hdr.seq_num + pkt.data_len;
                ack.hdr.window_size = SHAM_DATA_SIZE * 10;
                rudp_logf("SND ACK=%u WIN=%u", ack.hdr.ack_num, ack.hdr.window_size);
                sham_sendto(fd, &ack, peer);
            } else if (pkt.hdr.flags & SHAM_FIN) {
                uint32_t ackn = pkt.hdr.seq_num + 1; uint32_t myseq = seq;
                struct sham_packet ackp = {0};
                ackp.hdr.flags = SHAM_ACK; ackp.hdr.ack_num = ackn; ackp.hdr.seq_num = myseq;
                rudp_logf("RCV FIN SEQ=%u", pkt.hdr.seq_num);
                rudp_logf("SND ACK=%u WIN=%u", ackp.hdr.ack_num, ackp.hdr.window_size);
                sham_sendto(fd, &ackp, peer);
                struct sham_packet fin = {0};
                fin.hdr.flags = SHAM_FIN; fin.hdr.seq_num = myseq; fin.hdr.ack_num = ackn;
                rudp_logf("SND FIN SEQ=%u", fin.hdr.seq_num);
                sham_sendto(fd, &fin, peer);
                while (1) {
                    ssize_t t = sham_recvfrom(fd, &pkt, &from);
                    if (t > 0 && (pkt.hdr.flags & SHAM_ACK) && pkt.hdr.ack_num == myseq + 1) { rudp_logf("RCV ACK=%u", pkt.hdr.ack_num); break; }
                }
                break;
            }
        }
    }
    return 0;
}

int main(int argc, char **argv){
    if (argc < 4) {
        fprintf(stderr, "Usage: %s <server_ip> <server_port> <input_file> <output_file_name> [loss_rate]\n       or: %s <server_ip> <server_port> --chat [loss_rate]\n", argv[0], argv[0]);
        return 1;
    }
    const char *ip = argv[1];
    uint16_t port = (uint16_t)atoi(argv[2]);
    int chat_mode = 0;
    const char *infile = NULL; const char *outname = NULL;
    double loss_rate = 0.0;
    if (strcmp(argv[3], "--chat") == 0) {
        chat_mode = 1;
        if (argc >= 5) loss_rate = atof(argv[4]);
    } else {
        infile = argv[3];
        if (argc < 5) { fprintf(stderr, "Missing output file name\n"); return 1; }
        outname = argv[4];
        if (argc >= 6) loss_rate = atof(argv[5]);
    }

    rudp_log_init("client");
    int fd = create_udp();

    struct sockaddr_in srv = {0};
    srv.sin_family = AF_INET;
    inet_pton(AF_INET, ip, &srv.sin_addr);
    srv.sin_port = htons(port);

    uint32_t isn_cli=0, isn_srv=0;
    sham_client_handshake(fd, &srv, &isn_cli, &isn_srv, SHAM_DATA_SIZE*10);

    int win_pkts = SHAM_DEFAULT_WIN_PKTS;
    const char *envw = getenv("SHAM_WIN"); if (envw) win_pkts = atoi(envw);
    int rto = SHAM_DEFAULT_RTO_MS;
    const char *envr = getenv("SHAM_RTO_MS"); if (envr) rto = atoi(envr);

    if (chat_mode) {
        sham_chat_client(fd, &srv, isn_cli + 1, win_pkts, rto, loss_rate);
    } else {
        // Send a small filename header first: FNAME:<outname>\n
        char hdrline[512];
        snprintf(hdrline, sizeof(hdrline), "FNAME:%s\n", outname);
        struct sham_packet h = {0};
        h.hdr.seq_num = isn_cli + 1;
        h.data_len = strlen(hdrline);
        memcpy(h.data, hdrline, h.data_len);
        sham_sendto(fd, &h, &srv);
        uint32_t start_seq = isn_cli + 1 + (uint32_t)h.data_len;
        int f = open(infile, O_RDONLY);
        if (f < 0) { perror("open"); return 1; }
        uint32_t final_seq = 0;
        sham_send_file(fd, &srv, f, start_seq, &final_seq, win_pkts, rto);
        close(f);
        // Terminate using next sequence number after data
        uint32_t seq = final_seq; uint32_t ack = isn_srv + 1;
        sham_initiate_close(fd, &srv, &seq, &ack);
        close(fd);
        return 0;
    }

    close(fd);
    return 0;
}
