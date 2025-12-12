#include "prompt.h"

#include <sys/types.h>
#include <unistd.h>
#include <pwd.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX 255
#endif

static char SHELL_HOME[PATH_MAX] = {0};

const char *get_shell_home(void) {
    return SHELL_HOME[0] ? SHELL_HOME : NULL;
}

void init_shell_home(void) {
    if (!getcwd(SHELL_HOME, sizeof(SHELL_HOME))) {
        // Fallback to passwd dir if getcwd fails
        struct passwd *pw = getpwuid(getuid());
        if (pw && pw->pw_dir) {
            strncpy(SHELL_HOME, pw->pw_dir, sizeof(SHELL_HOME) - 1);
            SHELL_HOME[sizeof(SHELL_HOME) - 1] = '\0';
        } else {
            // last resort
            strncpy(SHELL_HOME, "/", sizeof(SHELL_HOME) - 1);
            SHELL_HOME[sizeof(SHELL_HOME) - 1] = '\0';
        }
    }
}

static void format_cwd(char *out, size_t out_sz) {
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) {
        snprintf(out, out_sz, "?");
        return;
    }
    const char *home = get_shell_home();
    if (home && strncmp(cwd, home, strlen(home)) == 0) {
        if (cwd[strlen(home)] == '\0') {
            snprintf(out, out_sz, "~");
            return;
        }
        if (cwd[strlen(home)] == '/') {
            snprintf(out, out_sz, "~%s", cwd + strlen(home));
            return;
        }
    }
    snprintf(out, out_sz, "%s", cwd);
}

void print_prompt(void) {
    char host[HOST_NAME_MAX + 1];
    if (gethostname(host, sizeof(host)) != 0) {
        snprintf(host, sizeof(host), "?");
    } else {
        host[HOST_NAME_MAX] = '\0';
    }

    uid_t uid = getuid();
    struct passwd *pw = getpwuid(uid);
    const char *user = pw && pw->pw_name ? pw->pw_name : "?";

    char cwd_disp[PATH_MAX];
    format_cwd(cwd_disp, sizeof(cwd_disp));

    fprintf(stdout, "<%s@%s:%s> ", user, host, cwd_disp);
    fflush(stdout);
}
