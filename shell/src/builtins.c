#include "builtins.h"
#include "parser.h"
#include "util.h"
#include "prompt.h"
#include "history.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>
#include <signal.h>
#include <sys/wait.h>
#include "jobs.h"
#include <strings.h>

static char PREV_DIR[PATH_MAX] = {0};

void builtins_init(void) {
    PREV_DIR[0] = '\0';
}

static void swap_prev_with(const char *cwd) {
    if (!cwd) return;
    if (PREV_DIR[0] == '\0') {
        strncpy(PREV_DIR, cwd, sizeof(PREV_DIR)-1);
        PREV_DIR[sizeof(PREV_DIR)-1] = '\0';
        return;
    }
    char tmp[PATH_MAX];
    strncpy(tmp, PREV_DIR, sizeof(tmp)-1); tmp[sizeof(tmp)-1]='\0';
    strncpy(PREV_DIR, cwd, sizeof(PREV_DIR)-1); PREV_DIR[sizeof(PREV_DIR)-1]='\0';
    (void)tmp; // tmp holds old prev; behavior requires toggling when '-' is used
}

static bool directory_exists(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool hop_one(const char *arg) {
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) return false;

    if (!arg || strcmp(arg, "~") == 0) {
        const char *home = get_shell_home();
        if (!home) return false;
        if (directory_exists(home) && chdir(home) == 0) {
            swap_prev_with(cwd);
            return true;
        }
        puts("No such directory!");
        return false;
    }
    if (strcmp(arg, ".") == 0) {
        return true; // do nothing
    }
    if (strcmp(arg, "..") == 0) {
        // parent of root stays at root
        if (chdir("..") == 0) {
            swap_prev_with(cwd);
            return true;
        }
        return true;
    }
    if (strcmp(arg, "-") == 0) {
        if (PREV_DIR[0] == '\0') return true; // do nothing if not set
        if (directory_exists(PREV_DIR) && chdir(PREV_DIR) == 0) {
            // swap current with prev
            strncpy(PREV_DIR, cwd, sizeof(PREV_DIR)-1);
            PREV_DIR[sizeof(PREV_DIR)-1]='\0';
            return true;
        }
        // If prev dir vanished, spec says do nothing (not error)
        return true;
    }
    // name (relative or absolute)
    if (directory_exists(arg) && chdir(arg) == 0) {
        swap_prev_with(cwd);
        return true;
    }
    puts("No such directory!");
    return false;
}

static bool parse_reveal_flags(const char **p, bool *flag_a, bool *flag_l) {
    // Parse sequences of -a and -l. A lone '-' is NOT a flag (treated as target).
    bool any = false;
    const char *s = *p;
    for (;;) {
        const char *save = s;
        if (*s != '-') break;
        // peek next char; if not 'a' or 'l', stop (so '-' can be a target)
        if (*(s+1) != 'a' && *(s+1) != 'l') break;
        s++;
        while (*s == 'a' || *s == 'l') {
            if (*s == 'a') *flag_a = true;
            if (*s == 'l') *flag_l = true;
            s++;
        }
        any = true;
        while (*s == ' ' || *s == '\t') s++;
        if (save == s) break;
    }
    *p = s;
    return any;
}

static int name_cmp(const void *a, const void *b) {
    const char *const *sa = (const char *const *)a;
    const char *const *sb = (const char *const *)b;
    return strcasecmp(*sa, *sb);
}

static bool reveal_run(bool flag_a, bool flag_l, const char *target) {
    char path[PATH_MAX];
    if (!target) {
        if (!getcwd(path, sizeof(path))) return false;
    } else if (strcmp(target, "~") == 0) {
        const char *home = get_shell_home();
        if (!home) { puts("No such directory!"); return false; }
        strncpy(path, home, sizeof(path)-1); path[sizeof(path)-1]='\0';
    } else if (strcmp(target, ".") == 0) {
        if (!getcwd(path, sizeof(path))) return false;
    } else if (strcmp(target, "..") == 0) {
        if (!getcwd(path, sizeof(path))) return false;
        // build parent path
        char *slash = strrchr(path, '/');
        if (slash && slash != path) *slash = '\0';
        else if (slash == path) path[1] = '\0'; // root stays '/'
    } else if (strcmp(target, "-") == 0) {
        if (PREV_DIR[0] == '\0') { puts("No such directory!"); return false; }
        strncpy(path, PREV_DIR, sizeof(path)-1); path[sizeof(path)-1]='\0';
    } else {
        strncpy(path, target, sizeof(path)-1); path[sizeof(path)-1]='\0';
    }

    DIR *dir = opendir(path);
    if (!dir) { puts("No such directory!"); return false; }

    // collect entries
    size_t cap = 32, n = 0;
    char **list = (char**)malloc(cap * sizeof(char*));
    if (!list) { closedir(dir); return false; }

    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        const char *name = de->d_name;
        if (!flag_a) {
            if (name[0] == '.') continue;
        }
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            if (!flag_a) continue; // hidden filter already covers '.' and '..'
        }
        if (n == cap) {
            cap *= 2;
            char **tmp = (char**)realloc(list, cap * sizeof(char*));
            if (!tmp) { /* OOM */ break; }
            list = tmp;
        }
        list[n++] = strdup(name);
    }
    closedir(dir);

    qsort(list, n, sizeof(char*), name_cmp);

    if (flag_l) {
        for (size_t i = 0; i < n; ++i) {
            puts(list[i]);
            free(list[i]);
        }
    } else {
        for (size_t i = 0; i < n; ++i) {
            fputs(list[i], stdout);
            if (i + 1 < n) fputc(' ', stdout);
            free(list[i]);
        }
        // Always end with a newline for non -l mode so redirections create files reliably
        fputc('\n', stdout);
        fflush(stdout);
    }
    free(list);
    return true;
}

static bool handle_hop(const char *args) {
    // hop ((~ | . | .. | - | name)*)?
    // Split by whitespace and process sequentially
    char *dup = args ? strdup(args) : NULL;
    bool any = false;
    if (!dup || !*dup) {
        hop_one("~");
        free(dup);
        return true;
    }
    char *tok = strtok(dup, " \t\r\n");
    while (tok) {
        any = true;
        hop_one(tok);
        tok = strtok(NULL, " \t\r\n");
    }
    free(dup);
    if (!any) hop_one("~");
    return true;
}

static bool handle_reveal(const char *args) {
    // reveal (-(a|l)*)* (~ | . |.. | - | name)?
    bool flag_a = false, flag_l = false;
    const char *p = args ? args : "";
    // consume spaces
    while (*p == ' ' || *p == '\t') p++;
    // parse flags
    parse_reveal_flags(&p, &flag_a, &flag_l);
    while (*p == ' ' || *p == '\t') p++;

    // parse optional target; ensure not too many args
    const char *start = p; size_t len = 0;
    if (*p) {
        const char *nstart; size_t nlen;
        if (!parse_name(&p, &nstart, &nlen)) {
            // support special tokens ~ . .. - which are not NAME if separated by spaces
            if (*p == '~' || (*p == '.' && (*(p+1) == '\0' || *(p+1) == ' ' || *(p+1) == '\t')) ||
                (*p == '-' && (*(p+1) == '\0' || *(p+1) == ' ' || *(p+1) == '\t'))) {
                nstart = p; nlen = 1; p += 1;
            } else if (p[0]=='.' && p[1]=='.' && (p[2]=='\0' || p[2]==' ' || p[2]=='\t')) {
                nstart = p; nlen = 2; p += 2;
            } else {
                puts("reveal: Invalid Syntax!");
                return true;
            }
        }
        while (*p == ' ' || *p == '\t') p++;
        if (*p) { puts("reveal: Invalid Syntax!"); return true; }
        start = nstart; len = nlen;
    }

    char buf[PATH_MAX];
    const char *target = NULL;
    if (len > 0) {
        if (len < sizeof(buf)) {
            memcpy(buf, start, len); buf[len] = '\0';
            target = buf;
        }
    }

    return reveal_run(flag_a, flag_l, target);
}

static bool handle_log(const char *args) {
    // log (purge | execute <index>)?
    // tokenize by spaces for simple forms only
    char *dup = args ? strdup(args) : NULL;
    if (!dup || !*dup) {
        history_print();
        free(dup);
        return true;
    }
    char *tok = strtok(dup, " \t\r\n");
    if (!tok) { free(dup); history_print(); return true; }
    if (strcmp(tok, "purge") == 0) {
        char *rest = strtok(NULL, " \t\r\n");
        if (rest) { puts("log: Invalid Syntax!"); free(dup); return true; }
        history_purge();
        free(dup);
        return true;
    }
    if (strcmp(tok, "execute") == 0) {
        char *idxs = strtok(NULL, " \t\r\n");
        char *extra = strtok(NULL, " \t\r\n");
        if (!idxs || extra) { puts("log: Invalid Syntax!"); free(dup); return true; }
        char *endp = NULL;
        long v = strtol(idxs, &endp, 10);
        if (*idxs == '\0' || *endp != '\0' || v <= 0) { puts("log: Invalid Syntax!"); free(dup); return true; }
        history_execute_index((size_t)v);
        free(dup);
        return true;
    }
    puts("log: Invalid Syntax!");
    free(dup);
    return true;
}

static bool handle_activities(const char *args) {
    // activities has no args
    const char *p = args; while (*p == ' ' || *p == '\t') p++;
    if (*p) return true; // ignore extras silently
    size_t n = jobs_active_count();
    if (n == 0) return true;
    pid_t *pids = malloc(n * sizeof(pid_t));
    const char **names = malloc(n * sizeof(char*));
    job_state_t *states = malloc(n * sizeof(job_state_t));
    int *jobs = malloc(n * sizeof(int));
    size_t got = jobs_list_active(pids, names, states, jobs, n);
    // sort by names
    for (size_t i = 0; i < got; ++i) {
        for (size_t j = i + 1; j < got; ++j) {
            if (strcmp(names[i], names[j]) > 0) {
                const char *tn = names[i]; names[i] = names[j]; names[j] = tn;
                pid_t tp = pids[i]; pids[i] = pids[j]; pids[j] = tp;
                job_state_t ts = states[i]; states[i] = states[j]; states[j] = ts;
            }
        }
    }
    for (size_t i = 0; i < got; ++i) {
        printf("[%d] : %s - %s\n", (int)pids[i], names[i], states[i] == JOB_RUNNING ? "Running" : "Stopped");
    }
    free(pids); free(names); free(states); free(jobs);
    return true;
}

static bool handle_ping(const char *args) {
    // ping <pid> <signal_number>
    char *dup = args ? strdup(args) : NULL;
    char *p = dup; if (!p) return true;
    char *pid_s = strtok(p, " \t\r\n");
    char *sig_s = strtok(NULL, " \t\r\n");
    char *extra = strtok(NULL, " \t\r\n");
    if (!pid_s || !sig_s || extra) { puts("Invalid syntax!"); free(dup); return true; }
    char *e1=NULL,*e2=NULL; long pidl = strtol(pid_s, &e1, 10); long sigl = strtol(sig_s, &e2, 10);
    if (*pid_s=='\0' || *e1!='\0' || *sig_s=='\0' || *e2!='\0') { puts("Invalid syntax!"); free(dup); return true; }
    int actual = (int)(sigl % 32);
    if (kill((pid_t)pidl, actual) != 0) {
        puts("No such process found");
    } else {
        printf("Sent signal %ld to process with pid %ld\n", sigl, pidl);
    }
    free(dup);
    return true;
}

static bool handle_fg(const char *args) {
    // fg [job_number]
    char *dup = args ? strdup(args) : NULL;
    int idx = -1;
    if (!dup || !*dup) {
        idx = jobs_latest_job_index();
    } else {
        char *tok = strtok(dup, " \t\r\n");
        char *extra = strtok(NULL, " \t\r\n");
        if (extra) { puts("No such job"); free(dup); return true; }
        char *endp=NULL; long jn = strtol(tok, &endp, 10); if (*tok=='\0' || *endp!='\0') { puts("No such job"); free(dup); return true; }
        int jidx = jobs_find_index_by_jobnum((int)jn);
        if (jidx < 0) { puts("No such job"); free(dup); return true; }
        idx = jidx;
    }
    if (idx < 0) { puts("No such job"); if (dup) free(dup); return true; }
    pid_t pid = jobs_get_pid_by_index(idx);
    const char *name = jobs_get_name_by_index(idx);
    job_state_t st = jobs_get_state_by_index(idx);
    if (st == JOB_STOPPED) kill(pid, SIGCONT);
    // Print the entire command when foregrounding
    if (name) puts(name);
    int status=0; waitpid(pid, &status, 0);
    jobs_remove_by_pid(pid);
    if (dup) free(dup);
    return true;
}

static bool handle_bg(const char *args) {
    // bg [job_number]
    char *dup = args ? strdup(args) : NULL;
    int idx = -1;
    if (!dup || !*dup) {
        idx = jobs_latest_job_index();
    } else {
        char *tok = strtok(dup, " \t\r\n");
        char *extra = strtok(NULL, " \t\r\n");
        if (extra) { puts("No such job"); free(dup); return true; }
        char *endp=NULL; long jn = strtol(tok, &endp, 10); if (*tok=='\0' || *endp!='\0') { puts("No such job"); free(dup); return true; }
        int jidx = jobs_find_index_by_jobnum((int)jn);
        if (jidx < 0) { puts("No such job"); free(dup); return true; }
        idx = jidx;
    }
    if (idx < 0) { puts("No such job"); if (dup) free(dup); return true; }
    pid_t pid = jobs_get_pid_by_index(idx);
    const char *name = jobs_get_name_by_index(idx);
    job_state_t st = jobs_get_state_by_index(idx);
    if (st == JOB_RUNNING) { puts("Job already running"); if (dup) free(dup); return true; }
    if (st == JOB_STOPPED) {
        kill(pid, SIGCONT);
        jobs_set_state_by_pid(pid, JOB_RUNNING);
        if (name) printf("[%d] %s &\n", jobs_get_jobnum_by_index(idx), name);
    }
    if (dup) free(dup);
    return true;
}
bool try_execute_builtin(const char *line) {
    if (!line) return true;
    // First token is command name
    const char *p = line; skip_spaces(&p);
    const char *name_start; size_t name_len;
    if (!parse_name(&p, &name_start, &name_len)) {
        // could also be hop with special tokens only: handle when full match
        if (strncmp(p, "hop", 3) == 0 && (p[3] == '\0' || is_space(p[3]))) {
            return handle_hop(p+3);
        }
        return false;
    }
    // extract command name
    char cmd[32];
    size_t n = name_len < sizeof(cmd)-1 ? name_len : sizeof(cmd)-1;
    memcpy(cmd, name_start, n); cmd[n] = '\0';

    if (strcmp(cmd, "hop") == 0) {
        return handle_hop(p);
    } else if (strcmp(cmd, "reveal") == 0) {
        return handle_reveal(p);
    } else if (strcmp(cmd, "log") == 0) {
        return handle_log(p);
    } else if (strcmp(cmd, "activities") == 0) {
        return handle_activities(p);
    } else if (strcmp(cmd, "ping") == 0) {
        return handle_ping(p);
    } else if (strcmp(cmd, "fg") == 0) {
        return handle_fg(p);
    } else if (strcmp(cmd, "bg") == 0) {
        return handle_bg(p);
    }
    return false;
}
