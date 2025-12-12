#include "input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *read_line(size_t *out_len) {
    char *line = NULL;
    size_t cap = 0;
    ssize_t n = getline(&line, &cap, stdin);
    if (n < 0) {
        free(line);
        return NULL; // EOF or error
    }
    // Strip trailing \n if present
    if (n > 0 && line[n - 1] == '\n') {
        line[n - 1] = '\0';
        n -= 1;
    }
    if (out_len) *out_len = (size_t)n;
    return line;
}
