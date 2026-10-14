/* SPDX-License-Identifier: MIT */
/* Host shim for the dev_* / pr_* print helpers; they print to stdout under
 * test.  The format string is handed to a variadic helper rather than used
 * directly, so the host compiler does not apply its own format checking to
 * kernel format strings (kernel %llu vs host unsigned long). */
#ifndef _SHIM_DEVPRINTK_H
#define _SHIM_DEVPRINTK_H
#include <stdio.h>
#include <stdarg.h>
static inline void _amdoss_shim_print(const char *lvl, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs(lvl, stdout);
	vprintf(fmt, ap);
	va_end(ap);
}
#define dev_info(dev, fmt, ...) do { (void)(dev); _amdoss_shim_print("info: ", fmt, ##__VA_ARGS__); } while (0)
#define dev_warn(dev, fmt, ...) do { (void)(dev); _amdoss_shim_print("warn: ", fmt, ##__VA_ARGS__); } while (0)
#define dev_err(dev, fmt, ...)  do { (void)(dev); _amdoss_shim_print("err: ",  fmt, ##__VA_ARGS__); } while (0)
#define pr_info(fmt, ...) _amdoss_shim_print("info: ", fmt, ##__VA_ARGS__)
#define pr_warn(fmt, ...) _amdoss_shim_print("warn: ", fmt, ##__VA_ARGS__)
#define pr_err(fmt, ...)  _amdoss_shim_print("err: ",  fmt, ##__VA_ARGS__)
#endif
