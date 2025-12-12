#ifndef INPUT_H
#define INPUT_H

#include <stddef.h>

// Reads a line from stdin using getline. Returns a malloc'd buffer or NULL on EOF/error.
// out_len (if non-NULL) receives the length (excluding final newline which is stripped).
char *read_line(size_t *out_len);

#endif // INPUT_H
