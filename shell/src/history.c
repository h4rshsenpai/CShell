#include "history.h"
#include "parser.h"
#include "util.h"
#include "exec.h"
#include "exec_posix.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>

static char *entries[HISTORY_MAX];
static size_t count = 0; // number of valid entries
static size_t head = 0;  // index of oldest
static char hist_path[PATH_MAX];

static void get_hist_path(void) {
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(hist_path, sizeof(hist_path), "%s/.csh_history", home);
    } else {
        snprintf(hist_path, sizeof(hist_path), ".csh_history");
    }
}

void history_init(void) {
    memset(entries, 0, sizeof(entries));
    count = 0; head = 0;
    get_hist_path();
    FILE *f = fopen(hist_path, "r");
    if (!f) return;
    char *line = NULL; size_t cap = 0; ssize_t n;
    while ((n = getline(&line, &cap, f)) >= 0) {
        if (n > 0 && line[n-1] == '\n') line[n-1] = '\0';
        if (*line) {
            if (count < HISTORY_MAX) {
                entries[count++] = strdup(line);
            } else {
                free(entries[head]);
                entries[head] = strdup(line);
                head = (head + 1) % HISTORY_MAX;
            }
        }
    }
    free(line);
    fclose(f);
}

void history_shutdown(void) {
    // write oldest -> newest
    FILE *f = fopen(hist_path, "w");
    if (!f) return;
    for (size_t i = 0; i < count; ++i) {
        size_t idx = (head + i) % HISTORY_MAX;
        if (entries[idx]) {
            fprintf(f, "%s\n", entries[idx]);
        }
    }
    fclose(f);
}

void history_add(const char *cmdline, bool skip) {
    if (!cmdline || !*cmdline) return;
    if (skip) return;
    // dedup against newest (exact match)
    if (count > 0) {
        size_t newest_idx = (head + count - 1) % HISTORY_MAX;
        if (entries[newest_idx] && strcmp(entries[newest_idx], cmdline) == 0) return;
    }
    if (count < HISTORY_MAX) {
        entries[count++] = strdup(cmdline);
    } else {
        free(entries[head]);
        entries[head] = strdup(cmdline);
        head = (head + 1) % HISTORY_MAX;
    }
}

void history_print(void) {
    for (size_t i = 0; i < count; ++i) {
        size_t idx = (head + i) % HISTORY_MAX;
        if (entries[idx]) puts(entries[idx]);
    }
}

void history_purge(void) {
    for (size_t i = 0; i < count; ++i) {
        size_t idx = (head + i) % HISTORY_MAX;
        free(entries[idx]);
        entries[idx] = NULL;
    }
    count = 0; head = 0;
}

const char *history_get_by_newest_index(size_t index) {
    if (index == 0 || index > count) return NULL;
    size_t newest = (head + count - 1) % HISTORY_MAX;
    size_t offset = index - 1;
    size_t idx = (newest + HISTORY_MAX - offset) % HISTORY_MAX;
    return entries[idx];
}

bool history_execute_index(size_t index) {
    const char *cmd = history_get_by_newest_index(index);
    if (!cmd) return false;
    // Do not store executed command per spec
    // Execute via POSIX path so it can be piped/redirected
    return exec_first_cmd_group(cmd);
}
