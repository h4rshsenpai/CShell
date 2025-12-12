#ifndef EXEC_POSIX_H
#define EXEC_POSIX_H

#include <stddef.h>
#include <stdbool.h>

// Execute first cmd_group of a validated line with pipes and redirections.
// Returns true if executed (or nothing to do), false on immediate setup error.
bool exec_first_cmd_group(const char *line);

#endif // EXEC_POSIX_H
