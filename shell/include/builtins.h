#ifndef BUILTINS_H
#define BUILTINS_H

#include <stdbool.h>
#include <stddef.h>

// Execute built-in commands hop, reveal, log.
// Returns true if a built-in was handled (whether success or error messages printed),
// false if not a built-in.
bool try_execute_builtin(const char *line);

// Track hop previous directory for '-'
void builtins_init(void);

#endif // BUILTINS_H
