#ifndef EXEC_H
#define EXEC_H

#include <stdbool.h>

// Execute a full shell_cmd but only intrinsics for Part B (no exec*). Returns true if handled or line is empty/whitespace.
bool execute_line_intrinsics(const char *line);

#endif // EXEC_H
