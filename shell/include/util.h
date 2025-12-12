#ifndef UTIL_H
#define UTIL_H

#include <stdbool.h>
#include <stddef.h>

bool is_space(char c);
void skip_spaces(const char **p);

// Extract a NAME token per grammar: [^|&><;\s]+
// On success, returns true and sets start/len to the token span.
// Advances *p to after the token.
bool parse_name(const char **p, const char **start, size_t *len);

#endif // UTIL_H
