#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void console_install(void);
int  console_getchar(void);
void console_putchar(int c);
void con_print(const char *s);
void con_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#ifdef __cplusplus
}
#endif
