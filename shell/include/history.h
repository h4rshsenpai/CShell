#ifndef HISTORY_H
#define HISTORY_H

#include <stddef.h>
#include <stdbool.h>

#define HISTORY_MAX 15

// Initialize history (load from file). Uses $HOME/.csh_history or fallback to current dir.
void history_init(void);
void history_shutdown(void); // flush to file

// Add entry if not identical to most recent. Skip if any atomic command name is "log".
void history_add(const char *cmdline, bool skip);

// Print from oldest to newest.
void history_print(void);

// Clear all
void history_purge(void);

// Execute by index (1 = newest, HISTORY_MAX = older); dispatcher provided by exec.c
bool history_execute_index(size_t index);

// For internal use by exec module
const char *history_get_by_newest_index(size_t index);

#endif // HISTORY_H
