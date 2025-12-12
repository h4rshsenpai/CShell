#include "parser.h"
#include "util.h"

#include <stddef.h>
#include <stdbool.h>

// Recursive-descent style parser for the grammar:
// shell_cmd  ->  cmd_group ((& | ;) cmd_group)* &?
// cmd_group ->  atomic (| atomic)*
// atomic -> name (name | input | output)*
// input -> < name | <name
// output -> > name | >name | >> name | >>name
// name -> [^|&><;\s]+

static bool parse_shell_cmd(const char **p);
static bool parse_cmd_group(const char **p);
static bool parse_atomic(const char **p);
static bool parse_input(const char **p);
static bool parse_output(const char **p);

static bool parse_shell_cmd(const char **p) {
    if (!parse_cmd_group(p)) return false;
    for (;;) {
        skip_spaces(p);
        if (**p != '&' && **p != ';') break;
        int ampersands = 0;
        if (**p == '&') {
            // consume one or two & (&& supported as separator)
            (*p)++; ampersands = 1;
            if (**p == '&') { (*p)++; ampersands = 2; }
        } else {
            (*p)++; // ';'
        }
        skip_spaces(p);
        // If next does not start a NAME, only a trailing single '&' is allowed
        const char *q = *p;
        skip_spaces(&q);
        const char *name_start; size_t name_len;
        if (!parse_name(&q, &name_start, &name_len)) {
            if (ampersands == 1) {
                *p = q;
                skip_spaces(p);
                return **p == '\0';
            }
            return false;
        }
        if (!parse_cmd_group(p)) return false;
    }
    skip_spaces(p);
    return **p == '\0';
}

static bool parse_cmd_group(const char **p) {
    if (!parse_atomic(p)) return false;
    skip_spaces(p);
    while (**p == '|') {
        (*p)++;
        skip_spaces(p);
        if (!parse_atomic(p)) return false;
        skip_spaces(p);
    }
    return true;
}

static bool parse_atomic(const char **p) {
    const char *start; size_t len;
    if (!parse_name(p, &start, &len)) return false;
    (void)start; (void)len;
    skip_spaces(p);
    for (;;) {
        const char *save = *p;
        const char *nstart; size_t nlen;
        if (parse_name(p, &nstart, &nlen)) {
            skip_spaces(p);
            continue;
        }
        *p = save;
        if (parse_input(p)) { skip_spaces(p); continue; }
        *p = save;
        if (parse_output(p)) { skip_spaces(p); continue; }
        *p = save;
        break;
    }
    return true;
}

static bool parse_input(const char **p) {
    const char *s = *p;
    if (*s != '<') return false;
    s++;
    skip_spaces(&s);
    const char *start; size_t len;
    if (!parse_name(&s, &start, &len)) return false;
    *p = s;
    return true;
}

static bool parse_output(const char **p) {
    const char *s = *p;
    if (*s != '>') return false;
    s++;
    if (*s == '>') s++; // handle >>
    skip_spaces(&s);
    const char *start; size_t len;
    if (!parse_name(&s, &start, &len)) return false;
    *p = s;
    return true;
}

bool validate_command_syntax(const char *s) {
    if (!s) return false;
    const char *p = s;
    skip_spaces(&p);
    if (*p == '\0') return true; // empty line is acceptable
    bool ok = parse_shell_cmd(&p);
    return ok;
}
