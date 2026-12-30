/* Kernel HOLLE Lite - engineering diagnostic shell (holle>)
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#ifndef HOLLE_SHELL_DIAG_H
#define HOLLE_SHELL_DIAG_H

#include <stdint.h>

int  holle_shell_execute(const char *line);
int  holle_shell_autotest(void);
void holle_shell_prompt(void);

#endif /* HOLLE_SHELL_DIAG_H */
