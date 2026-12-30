/* Kernel HOLLE Lite - shared engineering console primitives
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#ifndef HOLLE_CONSOLE_H
#define HOLLE_CONSOLE_H

#include <stdint.h>

void holle_console_putc(char c);
void holle_console_puts(const char *s);
void holle_console_put_u32(uint32_t v);
void holle_console_put_hex32(uint32_t v);
void holle_console_put_hex64(uint64_t v);
void holle_console_put_fixed2(uint32_t v);
void holle_console_put_int(int32_t v);
void holle_console_put_u64(uint64_t v);
int  holle_console_try_getc(void);

#endif /* HOLLE_CONSOLE_H */
