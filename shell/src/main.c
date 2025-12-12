#include "prompt.h"
#include "input.h"
#include "parser.h"
#include "exec.h"
#include "history.h"
#include "builtins.h"
#include "util.h"
#include "jobs.h"

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

static int line_contains_log_command(const char *line) {
    // naive scan for atomic command names equal to 'log' respecting NAME token boundaries
    const char *p = line;
    while (*p) {
        skip_spaces(&p);
        const char *start; size_t len;
        if (!parse_name(&p, &start, &len)) { p++; continue; }
        if (len == 3 && strncmp(start, "log", 3) == 0) return 1;
        // advance until separator of atomic or command
        skip_spaces(&p);
        while (*p && *p != '|' && *p != ';' && *p != '&') {
            // consume arguments/redirects as NAME or < > >>
            if (*p == '<' || *p == '>') { p++; if (*p == '>') p++; }
            skip_spaces(&p);
            if (!parse_name(&p, &start, &len)) { break; }
            skip_spaces(&p);
        }
        // move past separators
        if (*p == '|' || *p == ';' || *p == '&') p++;
    }
    return 0;
}

static volatile sig_atomic_t fg_pid = -1;
static volatile sig_atomic_t fg_pgid = -1;
static char FG_NAME[128] = {0};

static void sigint_handler(int sig) {
    (void)sig;
    if (fg_pgid > 0) kill(-fg_pgid, SIGINT);
}

static void sigtstp_handler(int sig) {
    (void)sig;
    if (fg_pgid > 0) {
        kill(-fg_pgid, SIGTSTP);
        // Ensure the fg job is tracked; if not present, add it using FG_NAME
        int idx = jobs_find_index_by_pid(fg_pid);
        if (idx < 0) {
            int jnum = jobs_add(fg_pid, FG_NAME[0] ? FG_NAME : "?");
            idx = jobs_find_index_by_jobnum(jnum);
        }
        jobs_set_state_by_pid(fg_pid, JOB_STOPPED);
        const char *name = jobs_get_name_by_index(idx);
        printf("[%d] Stopped %s\n", jobs_get_jobnum_by_index(idx), name ? name : "?");
    }
}

static void run_cmd_groups(const char *line) {
    // Split line into cmd_groups by top-level ; and & (and &&)
    const char *p = line;
    while (*p) {
        // Find next separator
        const char *start = p;
        int is_bg = 0;
        while (*p && *p != ';' && *p != '&') p++;
        if (*p == '&') {
            if (*(p+1) == '&') {
                // '&&' acts as sequential separator (not background)
                p++;
                is_bg = 0;
            } else {
                is_bg = 1;
            }
        }
        // Extract segment
        size_t len = (size_t)(p - start);
        while (len > 0 && (start[len-1] == ' ' || start[len-1] == '\t')) len--;
        if (len > 0) {
            char buf[1024];
            if (len >= sizeof(buf)) len = sizeof(buf) - 1;
            memcpy(buf, start, len); buf[len] = '\0';
            if (is_bg) {
                // Background: fork, run, don't wait, print job info
                pid_t pid = fork();
                if (pid == 0) {
                    // Child: redirect stdin to /dev/null
                    freopen("/dev/null", "r", stdin);
                    // Create separate process group for job control
                    setpgid(0, 0);
                    execute_line_intrinsics(buf);
                    _exit(0);
                } else if (pid > 0) {
                    int job_num = jobs_add(pid, buf);
                    // Only print job info if this '&' is at end of the input line
                    const char *q = p;
                    if (*q) q++; // move past '&'
                    while (*q == ' ' || *q == '\t' || *q == ';') q++;
                    if (*q == '\0') {
                        fprintf(stderr, "[%d] %d\n", job_num, pid);
                    }
                }
            } else {
                // Sequential: run and wait
                // Execute built-ins in parent so they affect shell state (e.g., hop)
                if (try_execute_builtin(buf)) {
                    // already handled in parent
                } else {
                    pid_t pid = fork();
                if (pid == 0) {
                    setpgid(0, 0);
                    execute_line_intrinsics(buf);
                    _exit(0);
                } else if (pid > 0) {
                            fg_pid = pid;
                            fg_pgid = pid;
                            // give terminal control to child process group
                            // Not strictly required for tests, but helps with signals
                            // tcsetpgrp might fail in non-tty environments; ignore errors
                            // (void)tcsetpgrp(STDIN_FILENO, fg_pgid);
                            strncpy(FG_NAME, buf, sizeof(FG_NAME)-1); FG_NAME[sizeof(FG_NAME)-1] = '\0';
                            int status = 0;
                            // Return promptly if stopped by SIGTSTP so prompt can appear
                            waitpid(pid, &status, WUNTRACED);
                            // regain terminal control
                            // (void)tcsetpgrp(STDIN_FILENO, getpgrp());
                            if (WIFSTOPPED(status)) {
                                // child is now tracked by handler; do not clear fg ids until after update
                            }
                            fg_pid = -1;
                            fg_pgid = -1;
                            FG_NAME[0] = '\0';
                }
                }
            }
        }
        if (*p) p++;
        while (*p == ' ' || *p == '\t') p++;
    }
}

int main(void) {
    init_shell_home();
    history_init();
    builtins_init();
    jobs_init();

    struct sigaction sa_int = {0}; sa_int.sa_handler = sigint_handler; sigaction(SIGINT, &sa_int, NULL);
    struct sigaction sa_tstp = {0}; sa_tstp.sa_handler = sigtstp_handler; sigaction(SIGTSTP, &sa_tstp, NULL);

    while (1) {
        jobs_check_and_report();
        print_prompt();
        size_t len = 0;
        char *line = read_line(&len);
        if (!line) {
            // Ctrl-D (EOF)
            puts("logout");
            jobs_kill_all();
            history_shutdown();
            return 0;
        }
        if (len == 0) { free(line); continue; }

        if (!validate_command_syntax(line)) {
            fprintf(stdout, "Invalid Syntax!\n");
            fflush(stdout);
            free(line);
            continue;
        }

        // Run all cmd_groups sequentially or in background
        run_cmd_groups(line);

            // Surface any background job notifications immediately after command execution
            jobs_check_and_report();

        int skip_log = line_contains_log_command(line);
        history_add(line, skip_log != 0);

        free(line);
    }

    history_shutdown();
    return 0;
}
