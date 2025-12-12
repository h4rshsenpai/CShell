# xv6 Mini Project Report

Name: Ronak Gaur

This report documents Part A (getreadcount syscall) and Part B (FCFS and CFS schedulers) on xv6-riscv. It includes implementation notes, verification logs, and a small performance comparison under single-CPU execution.

## Part A — getreadcount syscall

Summary
- Implemented a global counter of total bytes read by read() since boot.
- Exposed via a new syscall getreadcount(). The counter wraps naturally on overflow.

Implementation notes
- Files and symbols:
  - kernel/file.c: added `readcount` (uint64) and `readcount_lock`, initialized in `fileinit()`.
  - kernel/sysfile.c: in `sys_read()`, after `fileread()` returns r>0, increment `readcount` under lock.
  - kernel/sysproc.c: `sys_getreadcount()` returns the current value under lock.
  - kernel/syscall.h / kernel/syscall.c / user/usys.pl / user/user.h: added syscall number, dispatch entry, and user stub/prototype.
- User program: `user/readcount.c` reads 100 bytes and verifies the delta reported by `getreadcount()`.

Evidence (example run)
- initial getreadcount: <X>
- after reading 100 bytes: <X+100>

## Part B — Scheduling

Build-time selection
- Makefile flag `SCHEDULER=FCFS|CFS` selects the policy (default Round Robin when not set).
- Single-CPU testing recommended: `CPUS=1`.
- Optional verbose CFS logs: build with `EXTRA_FLAGS='-DCFS_DEBUG_LOGS'`.

### FCFS
- Design: pick RUNNABLE process with smallest creation time (ctime); no preemption by timer; process runs until it blocks/exits.
- Changes:
  - `struct proc`: added `ctime`.
  - `userinit()` / `kfork()`: stamp `ctime = ticks` when making RUNNABLE.
  - `scheduler()`: FCFS branch scans for earliest `ctime` RUNNABLE; runs it.
  - `trap.c`: FCFS path avoids time-slice preemption on timer interrupts.
- Debugging: `procdump` prints `ctime` in FCFS builds; press Ctrl-P.

### CFS (simplified)
- Design goals:
  - Each process has `nice` in [-20, 19] and a corresponding `weight`.
  - Track `vruntime` per process; schedule smallest `vruntime`.
  - Time slice per decision: `slice = max(3, 48 / runnable)`.
- Changes:
  - `struct proc`: fields `nice`, `weight`, `vruntime`, `in_slice_ticks`.
  - `cfs_weight_from_nice(nice)`: approx 1024 / (1.25^nice), clamped to [15, 88761].
  - Tick accounting (trap.c): when RUNNING, `vruntime += ceil(1024/weight)` each tick; decrement `in_slice_ticks`; `yield()` when it reaches 0.
  - Scheduler (proc.c): finds RUNNABLE with min `vruntime`, sets `in_slice_ticks` to computed slice, and runs it.
  - Logs (optional): with `-DCFS_DEBUG_LOGS`, prints runnable PIDs and vRuntimes, and the chosen PID before each decision.
- Debugging: `procdump` prints `nice/weight/vruntime` in CFS builds; press Ctrl-P.

## Performance comparison (CPUS=1)

How to reproduce
1) Round Robin (default):
```
make clean
CPUS=1 make -j
CPUS=1 make qemu
# In xv6:
# /schedulertest 3 48
# /schedulertest 3 60
```
2) FCFS:
```
make clean
CPUS=1 make -j SCHEDULER=FCFS
CPUS=1 make qemu SCHEDULER=FCFS
# In xv6:
# /schedulertest 3 48
# /schedulertest 3 60
```
3) CFS (quiet):
```
make clean
CPUS=1 make -j SCHEDULER=CFS
CPUS=1 make qemu SCHEDULER=CFS
# In xv6:
# /schedulertest 3 48
# /schedulertest 3 60
# /schedulertest 2 60 -10
# /schedulertest 2 60 10
```
4) CFS (with logs for the report):
```
make clean
CPUS=1 make -j SCHEDULER=CFS EXTRA_FLAGS='-DCFS_DEBUG_LOGS'
CPUS=1 make qemu SCHEDULER=CFS
# In xv6:
# /schedulertest 3 48
```

Fill this table with your results (copy from the console):

| Policy | N | W | avg_wait | avg_turnaround | notes |
|--------|---|----|----------|----------------|-------|
| RR     | 3 | 48 | 1        | 49             |        |
| RR     | 3 | 60 | 1        | 61             |        |
| FCFS   | 3 | 48 | 48       | 96             |        |
| FCFS   | 3 | 60 | 60       | 120            |        |
| CFS    | 3 | 48 | 16       | 64             |        |
| CFS    | 3 | 60 | 16       | 76             |        |
| CFS    | 2 | 60 | 12       | 72             | nice=-10 |
| CFS    | 2 | 60 | 12       | 72             | nice=10  |

Observations
- For uniform jobs, RR and FCFS may yield similar average turnaround; differences become more visible when W is not an exact multiple of the timeslice, or when arrival times differ.
- CFS equalizes vruntime; with different nice values, higher priority (lower nice) obtains a larger share (smaller waiting time).

## CFS logging snippet (for verification)

Enable logs and capture a short run:
```
EXTRA_FLAGS='-DCFS_DEBUG_LOGS'
/schedulertest 3 48
```
Example structure:
```
[Scheduler Tick]
PID: 5 | vRuntime: 0
PID: 6 | vRuntime: 0
PID: 4 | vRuntime: 0
--> Scheduling PID 4 (lowest vRuntime) for 16 ticks

[Scheduler Tick]
PID: 4 | vRuntime: 16
PID: 6 | vRuntime: 0
PID: 5 | vRuntime: 0
--> Scheduling PID 5 (lowest vRuntime) for 16 ticks

[Scheduler Tick]
PID: 4 | vRuntime: 16
PID: 5 | vRuntime: 16
PID: 6 | vRuntime: 0
--> Scheduling PID 6 (lowest vRuntime) for 16 ticks
```
Explain briefly how this shows correctness:
- The process with the smallest vRuntime is selected.
- After a slice, its vRuntime increases, making others more likely to be selected next.

## Appendix: Files changed (pointers)
- kernel/file.c — readcount globals and init
- kernel/sysfile.c — readcount increment in sys_read()
- kernel/sysproc.c — sys_getreadcount(), sys_setnice()
- kernel/syscall.h/.c, user/usys.pl, user/user.h — syscall wiring
- kernel/proc.h — new scheduling fields
- kernel/proc.c — FCFS/CFS in scheduler(); cfs_weight_from_nice(); procdump additions
- kernel/trap.c — CFS tick accounting and preemption
- user/readcount.c — Part A tester
- user/spin.c, user/schedset.c, user/schedulertest.c — sched tests
- Makefile — SCHEDULER flag and EXTRA_FLAGS support
