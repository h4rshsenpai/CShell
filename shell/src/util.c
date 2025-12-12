#include "util.h"

#include <stddef.h>
#include <stdbool.h>

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

void skip_spaces(const char **p) {
    const char *s = *p;
    while (*s && is_space(*s)) s++;
    *p = s;
}

bool parse_name(const char **p, const char **start, size_t *len) {
    const char *s = *p;
    if (!*s) return false;
    // name -> [^|&><;\s]+
    const char *begin = s;
    while (*s && *s != '|' && *s != '&' && *s != '>' && *s != '<' && *s != ';' && !is_space(*s)) {
        s++;
    }
    if (s == begin) return false;
    if (start) *start = begin;
    if (len) *len = (size_t)(s - begin);
    *p = s;
    return true;
}
