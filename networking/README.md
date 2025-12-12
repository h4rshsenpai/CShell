# S.H.A.M. over UDP

A minimal reliable transport built on UDP implementing:
- SHAM header (seq, ack, flags, window size)
- Three-way handshake and four-way termination
- Sliding window with cumulative ACKs
- Retransmission with timeout
- File transfer and interactive chat modes

This is a teaching implementation intended for a mini-project. Not production-safe.

## Build

Requires: gcc and POSIX sockets (Linux).

```
make
```

## Usage

Start server (listens on port 9090 by default):
```
./bin/server 9090
```

Start client to send a file:
```
./bin/client 127.0.0.1 9090 send path/to/file
```

Start client in chat mode:
```
./bin/client 127.0.0.1 9090 chat
```

## Protocol Notes

- Data segment size: 1024 bytes.
- Sender sliding window: default 10 packets (can be changed via env SHAM_WIN=...).
- RTO: 500ms (env SHAM_RTO_MS=...).

## Layout

- `src/sham.h`: Header, constants, helpers
- `src/common.[ch]`: UDP helpers, timing, logging
- `src/server.c`: SHAM server supporting file receive and chat
- `src/client.c`: SHAM client supporting file send and chat

## Limitations

- Single client at a time
- No congestion control, only flow control via window_size
- Basic buffering for out-of-order reception (simple map)
