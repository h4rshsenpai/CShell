#ifndef PARSER_H
#define PARSER_H

#include <stdbool.h>
#include <stddef.h>

// Validate input string against the grammar in Part A.3.
// Returns true if valid, false otherwise.
bool validate_command_syntax(const char *s);

#endif // PARSER_H
