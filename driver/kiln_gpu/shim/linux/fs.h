/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/fs.h>: the file/inode/file_operations surface the node
 * registration names (its own fops tables and llseek), nothing more. */
#ifndef _SHIM_LINUX_FS_H
#define _SHIM_LINUX_FS_H
#include "linux/types.h"
#include <string.h>   /* memset: the ioctl path clears its reply buffers */

typedef long long loff_t;
typedef unsigned long size_t_compat_t;

struct file { int _shim_unused; };
struct inode { int _shim_unused; };

struct file_operations {
	void	*owner;
	loff_t	(*llseek)(struct file *, loff_t, int);
	int	(*open)(struct inode *, struct file *);
	int	(*release)(struct inode *, struct file *);
	long	(*unlocked_ioctl)(struct file *, unsigned int, unsigned long);
	long	(*compat_ioctl)(struct file *, unsigned int, unsigned long);
	unsigned int (*poll)(struct file *, void *);
	long	(*read)(struct file *, char *, size_t, loff_t *);
};

loff_t noop_llseek(struct file *filp, loff_t offset, int whence);

/* The user-copy helpers <linux/fs.h> pulls in through <linux/uaccess.h>.  The
 * node tests never copy across the user boundary; these exist so the glue - and
 * the ioctl path in particular - compiles and links against the host shim. */
static inline unsigned long copy_to_user(void *to, const void *from, size_t n)
{ (void)to; (void)from; (void)n; return 0; }
static inline unsigned long copy_from_user(void *to, const void *from, size_t n)
{ (void)to; (void)from; (void)n; return 0; }
#endif
