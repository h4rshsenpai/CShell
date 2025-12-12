#ifndef PROMPT_H
#define PROMPT_H

#include <stddef.h>

void init_shell_home(void);
void print_prompt(void);

const char *get_shell_home(void);

#endif // PROMPT_H
