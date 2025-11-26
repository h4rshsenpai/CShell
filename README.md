# CShell - POSIX-compliant Shell written entirely in C

This repository contains my implementation of MP1 for my systems course CS3.301 
at IIIT Hyderabad.  It features a custom UNIX-like shell, a reliable data transer protocol over UDP supporting file transfer and chat, and core OS kernel modifications  to xv6 including scheduling upgrades and a custom syscall.


---

## :pushpin: Componenets 

### :shell: Shell

A modular shell written in C with:
- Prompt rendering with `~` exanpansion
- Input parsing according to the provided Context-Free-Grammar
- Built-in commands: `hop`, `reveal`, `log`, `activities`, `ping`, `fg`, `bg`
- Pipes (`|`) and redirection (`<`,`>`,`>>`)
- Job control using signals (Ctrl-C, Ctrl-Z, Ctrl-D)
- Persistent command history

**Build**

```sh
cd shell
make all
./shell.out
```

### Networking - S.H.A.M. Protocol

Custom reliable data transfer built on UDP:
- Three-way handshake + graceful teardown
- Sliding window with cumulative ACKs
- Retransmission with timeout + loss simulation
- File transfer mode with MD5 validation
- Interactive chat mode
- Verbose logging

**Build**

**Server**
```sh
./server <port> [--chat] [loss_rate]
```

**Client**
```sh
./client <server_ip> <server_port> <input_file> <output_file> [loss_rate]
# or
./client <server_ip> <server_port> --chat [loss_rate]
```

### xv6 Kernel Modifications

Includes:
1. **`getreadcount()`** syscall - tracks total bytes read since boot
2. Scheduler enhancements:
	- Round Robin (default)
	- FCFS
	- Simplified CFS with vruntime tracking

:arrow_right: Logs scheduler decisions for a detailed report 

**Build example:**
```sh
make clean && make qemu SCHEDULER=CFS
```

Report available in **`xv6/report.md`**
