#include "exec.h"
#include "exec_posix.h"
#include "parser.h"
#include "builtins.h"
#include "history.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>

static void exec_segment(const char *beg, const char *end) {
    // Trim spaces
    while (beg < end && (*beg == ' ' || *beg == '\t')) beg++;
    while (end > beg && (*(end-1) == ' ' || *(end-1) == '\t')) end--;
    if (beg >= end) return;
    char buf[1024];
    size_t len = (size_t)(end - beg);
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, beg, len); buf[len] = '\0';
    // Always use POSIX executor for the segment; it will handle built-ins per-stage too.
    (void)exec_first_cmd_group(buf);
}

// For Part B, we only support built-ins. Return true for empty/whitespace.
bool execute_line_intrinsics(const char *line) {
    const char *p = line; skip_spaces(&p);
    if (!*p) return true;
    // Execute only the first cmd_group before any ';' or '&' (or '&&').
    const char *s = p;
    while (*s && *s != ';' && *s != '&') s++;
    exec_segment(p, s);
    return true;
}

// ===== POSIX execution (first cmd_group only) =====

typedef struct {
    char **argv;
    size_t argc;
    // track all redirections left-to-right
    char **in_files; size_t in_count, in_cap;
    char **out_files; int *out_appends; size_t out_count, out_cap;
    // convenience (last seen)
    char *in_file;   // last input redirection
    char *out_file;  // last output redirection
    int out_append;  // 0 for >, 1 for >>
} atomic_cmd;

static void acmd_init(atomic_cmd *a) { memset(a, 0, sizeof(*a)); }
static void acmd_free(atomic_cmd *a) {
    for (size_t i = 0; i < a->argc; ++i) free(a->argv[i]);
    free(a->argv);
    for (size_t i = 0; i < a->in_count; ++i) free(a->in_files[i]);
    free(a->in_files);
    for (size_t i = 0; i < a->out_count; ++i) free(a->out_files[i]);
    free(a->out_files);
    free(a->out_appends);
    free(a->in_file);
    free(a->out_file);
}

static bool parse_first_cmd_group(const char *line, atomic_cmd **out_cmds, size_t *out_n) {
    const char *p = line;
    skip_spaces(&p);
    // capture until top-level separator ; or & or &&
    const char *end = p;
    for (const char *s = p; *s; ++s) {
        if (*s == ';' || *s == '&') { break; }
        end = s + 1;
    }
    // Now parse atomic groups separated by |
    size_t cap = 4, n = 0; atomic_cmd *arr = calloc(cap, sizeof(atomic_cmd));
    if (!arr) return false;
    const char *seg_start = p;
    const char *s = p;
    while (s <= end) {
        if (s == end || *s == '|') {
            // parse atomic from seg_start..s
            atomic_cmd cmd; acmd_init(&cmd);
            const char *q = seg_start;
            skip_spaces(&q);
            // first NAME is command
            const char *name_start; size_t name_len;
            if (!parse_name(&q, &name_start, &name_len)) { acmd_free(&cmd); /* empty? */ }
            else {
                cmd.argv = malloc(sizeof(char*) * 4); size_t argv_cap = 4; cmd.argc = 0;
                char *name = strndup(name_start, name_len);
                cmd.argv[cmd.argc++] = name;
                // parse rest: names or redirections
                for (;;) {
                    skip_spaces(&q);
                    if (q >= s) break;
                    if (*q == '<') {
                        q++;
                        skip_spaces(&q);
                        const char *ns; size_t nl;
                        if (!parse_name(&q, &ns, &nl)) { /* invalid; stop */ break; }
                        // record in list (grow)
                        if (cmd.in_count == cmd.in_cap) {
                            cmd.in_cap = cmd.in_cap ? cmd.in_cap * 2 : 2;
                            cmd.in_files = realloc(cmd.in_files, sizeof(char*) * cmd.in_cap);
                        }
                        cmd.in_files[cmd.in_count++] = strndup(ns, nl);
                        free(cmd.in_file); cmd.in_file = strndup(ns, nl);
                        continue;
                    }
                    if (*q == '>') {
                        q++;
                        int append = 0;
                        if (*q == '>') { append = 1; q++; }
                        skip_spaces(&q);
                        const char *ns; size_t nl;
                        if (!parse_name(&q, &ns, &nl)) { /* invalid; stop */ break; }
                        if (cmd.out_count == cmd.out_cap) {
                            cmd.out_cap = cmd.out_cap ? cmd.out_cap * 2 : 2;
                            cmd.out_files = realloc(cmd.out_files, sizeof(char*) * cmd.out_cap);
                            cmd.out_appends = realloc(cmd.out_appends, sizeof(int) * cmd.out_cap);
                        }
                        cmd.out_files[cmd.out_count] = strndup(ns, nl);
                        cmd.out_appends[cmd.out_count] = append;
                        cmd.out_count++;
                        free(cmd.out_file); cmd.out_file = strndup(ns, nl); cmd.out_append = append;
                        continue;
                    }
                    const char *ns; size_t nl;
                    if (parse_name(&q, &ns, &nl)) {
                        if (cmd.argc + 1 >= argv_cap) { argv_cap *= 2; cmd.argv = realloc(cmd.argv, sizeof(char*) * argv_cap); }
                        cmd.argv[cmd.argc++] = strndup(ns, nl);
                    } else {
                        // unknown token; break
                        break;
                    }
                }
                if (cmd.argv) {
                    if (cmd.argc + 1 >= 1) {
                        if (cmd.argc == 0) { free(cmd.argv); cmd.argv = NULL; }
                        else {
                            cmd.argv = realloc(cmd.argv, sizeof(char*) * (cmd.argc + 1));
                            cmd.argv[cmd.argc] = NULL;
                        }
                    }
                }
                if (n == cap) { cap *= 2; atomic_cmd *tmp = realloc(arr, sizeof(atomic_cmd) * cap); if (!tmp) { acmd_free(&cmd); break; } arr = tmp; }
                arr[n++] = cmd;
            }
            if (s == end) break;
            seg_start = s + 1;
        }
        if (s == end) break;
        s++;
    }
    *out_cmds = arr; *out_n = n;
    return true;
}

static bool is_builtin_cmd(const char *name) {
    if (!name) return false;
    // Limited list used in this project
    return strcmp(name, "hop") == 0 || strcmp(name, "reveal") == 0 || strcmp(name, "log") == 0 ||
           strcmp(name, "activities") == 0 || strcmp(name, "ping") == 0 || strcmp(name, "fg") == 0 ||
           strcmp(name, "bg") == 0;
}

static pid_t spawn_process(atomic_cmd *cmd, int in_fd, int out_fd) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        // child: set up redirections (left-to-right semantics)
        if (cmd->in_count > 0) {
            for (size_t i = 0; i < cmd->in_count; ++i) {
                int fd = open(cmd->in_files[i], O_RDONLY);
                if (fd < 0) { dprintf(STDOUT_FILENO, "No such file or directory\n"); _exit(127); }
                if (i + 1 == cmd->in_count) {
                    if (dup2(fd, STDIN_FILENO) < 0) { _exit(127); }
                }
                close(fd);
            }
        } else if (in_fd != -1) {
            if (dup2(in_fd, STDIN_FILENO) < 0) { _exit(127); }
        }
        if (cmd->out_count > 0) {
            for (size_t i = 0; i < cmd->out_count; ++i) {
                int flags = O_WRONLY | O_CREAT | (cmd->out_appends[i] ? O_APPEND : O_TRUNC);
                int fd = open(cmd->out_files[i], flags, 0666);
                if (fd < 0) { dprintf(STDOUT_FILENO, "Unable to create file for writing\n"); _exit(127); }
                if (i + 1 == cmd->out_count) {
                    if (dup2(fd, STDOUT_FILENO) < 0) { _exit(127); }
                }
                close(fd);
            }
        } else if (out_fd != -1) {
            if (dup2(out_fd, STDOUT_FILENO) < 0) { _exit(127); }
        }
        // Close pipe ends if inherited
        if (in_fd != -1) close(in_fd);
        if (out_fd != -1) close(out_fd);
        // exec builtin in child if matches; else external
        if (is_builtin_cmd(cmd->argv && cmd->argv[0] ? cmd->argv[0] : NULL)) {
            // Reconstruct command string from argv for builtin handler
            // Join tokens with single spaces
            size_t bufcap = 0, buflen = 0;
            for (size_t i = 0; i < cmd->argc; ++i) buflen += strlen(cmd->argv[i]) + 1;
            bufcap = buflen + 1;
            char *buf = malloc(bufcap); buf[0] = '\0';
            for (size_t i = 0; i < cmd->argc; ++i) {
                strcat(buf, cmd->argv[i]); if (i + 1 < cmd->argc) strcat(buf, " ");
            }
            try_execute_builtin(buf);
            free(buf);
            _exit(0);
        } else {
            execvp(cmd->argv[0], cmd->argv);
            dprintf(STDOUT_FILENO, "Command not found!\n");
            _exit(127);
        }
    }
    return pid;
}

bool exec_first_cmd_group(const char *line) {
    atomic_cmd *cmds = NULL; size_t n = 0;
    if (!parse_first_cmd_group(line, &cmds, &n) || n == 0) { free(cmds); return false; }
    // Set up pipes
    int prev_read = -1;
    pid_t *pids = calloc(n, sizeof(pid_t));
    for (size_t i = 0; i < n; ++i) {
        int pipefd[2] = {-1, -1};
        int out_fd = -1;
        if (i + 1 < n) {
            if (pipe(pipefd) != 0) { /* fail soft */ }
            out_fd = pipefd[1];
        }
        pids[i] = spawn_process(&cmds[i], prev_read, out_fd);
        if (prev_read != -1) close(prev_read);
        if (out_fd != -1) close(out_fd);
        if (i + 1 < n) prev_read = pipefd[0];
    }
    if (prev_read != -1) close(prev_read);
    // wait all
    for (size_t i = 0; i < n; ++i) {
        if (pids[i] > 0) {
            int status; (void)status; waitpid(pids[i], &status, 0);
        }
    }
    free(pids);
    for (size_t i = 0; i < n; ++i) acmd_free(&cmds[i]);
    free(cmds);
    return true;
}
