// SPDX-License-Identifier: GPL-2.0
/*
 * amdoss_identity.c - driver-identity node for the amdxdna replacement module.
 *
 * Exposes the running module's identity (name, version, srcversion) at module
 * init time - independently of, and before, any device bind - through two
 * independent surfaces:
 *
 *   debugfs: <debugfs>/amdoss/identity      (readable when debugfs is mounted)
 *   sysfs:   /sys/module/<modname>/identity (reachable when debugfs is not)
 *
 * The srcversion is obtained from the *running* module:
 *   - THIS_MODULE->srcversion when CONFIG_MODULE_SRCVERSION_ALL (or
 *     MODULE_SRCVERSION_FORCE) makes it non-NULL, else
 *   - read from /sys/module/<name>/srcversion via kernel_read_file_from_path().
 * It is never hard-coded.
 *
 * Contract:
 *   int  amdoss_identity_init(void);
 *   void amdoss_identity_exit(void);
 *
 * Copyright (C) 2026, Advanced Micro Devices, Inc.
 */

#include <linux/module.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/vmalloc.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/kernel_read_file.h>

#include "amdoss_identity.h"

/* Maximum length of the rendered identity block (name, version, srcversion). */
#define AMDOSS_IDENTITY_BLEN	512

/* debugfs root for the identity node: <debugfs>/amdoss */
#define AMDOSS_DBGFS_DIR	"amdoss"
#define AMDOSS_DBGFS_FILE	"identity"

/* sysfs module attribute name: /sys/module/<modname>/identity */
#define AMDOSS_SYSFS_ATTR	"identity"

#if IS_ENABLED(CONFIG_DEBUG_FS)
static struct dentry *amdoss_dbgfs_dir;
#endif

/*
 * Resolve the srcversion of the running module.
 *
 * Preferred source is the in-memory struct module, which the build populates
 * when CONFIG_MODULE_SRCVERSION_ALL (or MODULE_SRCVERSION_FORCE) is set. When it
 * is not populated we fall back to reading the module's own sysfs attribute
 * /sys/module/<name>/srcversion, resolved at runtime from THIS_MODULE->name, so
 * the value reflects the module actually executing.
 *
 * Returns 0 on success with a NUL-terminated value in @out, or a negative
 * errno.
 */
static int amdoss_identity_srcversion(char *out, size_t size)
{
	char *path;
	char *buf = NULL;
	size_t file_size = 0;
	ssize_t read;
	int ret;

	if (THIS_MODULE->srcversion) {
		strscpy(out, THIS_MODULE->srcversion, size);
		return 0;
	}

	path = kasprintf(GFP_KERNEL, "/sys/module/%s/srcversion",
			 THIS_MODULE->name);
	if (!path)
		return -ENOMEM;

	read = kernel_read_file_from_path(path, 0, (void **)&buf, PAGE_SIZE,
					  &file_size, READING_UNKNOWN);
	kfree(path);
	if (read < 0) {
		ret = (int)read;
		goto out;
	}

	if (read == 0) {
		ret = -ENODATA;
		goto out;
	}

	/* The attribute value is newline terminated; strip trailing space. */
	while (read > 0 && (buf[read - 1] == '\n' || buf[read - 1] == '\r' ||
			       buf[read - 1] == ' '))
		read--;

	if (read == 0) {
		ret = -ENODATA;
		goto out;
	}

	if ((size_t)read >= size) {
		ret = -E2BIG;
		goto out;
	}

	memcpy(out, buf, read);
	out[read] = '\0';
	ret = 0;
out:
	kvfree(buf);
	return ret;
}

/*
 * Render the identity block. Shared by the debugfs and the sysfs readers so
 * both surfaces report exactly the same, freshly resolved values.
 *
 * Returns the number of bytes written (excluding the terminating NUL).
 */
static int amdoss_identity_format(char *buf, size_t size)
{
	char srcversion[64];
	const char *name = THIS_MODULE->name;
	const char *version = THIS_MODULE->version;
	int len = 0;
	int ret;

	ret = amdoss_identity_srcversion(srcversion, sizeof(srcversion));
	if (ret)
		/* Still report what is known; make the gap explicit. */
		strscpy(srcversion, "<unavailable>", sizeof(srcversion));

	len += scnprintf(buf + len, size - len, "name:       %s\n", name);
	len += scnprintf(buf + len, size - len, "version:    %s\n",
			 version ? version : "<unavailable>");
	len += scnprintf(buf + len, size - len, "srcversion: %s\n", srcversion);

	return len;
}

/* ---------------------------------------------------------------------- */
/* sysfs: /sys/module/<modname>/identity                                   */
/* ---------------------------------------------------------------------- */

static ssize_t amdoss_identity_sysfs_show(const struct module_attribute *mattr,
					  struct module_kobject *mk, char *buf)
{
	return amdoss_identity_format(buf, PAGE_SIZE);
}

static struct module_attribute amdoss_identity_attr = {
	.attr = { .name = AMDOSS_SYSFS_ATTR, .mode = 0444 },
	.show = amdoss_identity_sysfs_show,
};

/* ---------------------------------------------------------------------- */
/* debugfs: <debugfs>/amdoss/identity                                      */
/* ---------------------------------------------------------------------- */

#if IS_ENABLED(CONFIG_DEBUG_FS)
static int amdoss_identity_show(struct seq_file *m, void *v)
{
	char *buf;
	int len;

	buf = kmalloc(AMDOSS_IDENTITY_BLEN, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	len = amdoss_identity_format(buf, AMDOSS_IDENTITY_BLEN);
	if (len < 0) {
		kfree(buf);
		return len;
	}

	seq_write(m, buf, len);
	kfree(buf);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(amdoss_identity);

static void amdoss_identity_dbgfs_create(void)
{
	amdoss_dbgfs_dir = debugfs_create_dir(AMDOSS_DBGFS_DIR, NULL);
	if (IS_ERR_OR_NULL(amdoss_dbgfs_dir)) {
		amdoss_dbgfs_dir = NULL;
		return;
	}

	debugfs_create_file(AMDOSS_DBGFS_FILE, 0444, amdoss_dbgfs_dir, NULL,
			    &amdoss_identity_fops);
}
#endif /* CONFIG_DEBUG_FS */

/* ---------------------------------------------------------------------- */
/* contracted interface                                                    */
/* ---------------------------------------------------------------------- */

/**
 * amdoss_identity_init - create the driver-identity node.
 *
 * Runs from module init, before any device probe, so the identity is readable
 * with no device bound. Creates the sysfs module attribute
 * /sys/module/<modname>/identity and, when debugfs is enabled, the
 * <debugfs>/amdoss/identity file.
 *
 * Returns 0 on success, or a negative errno if the sysfs surface could not be
 * created (the mandatory one, since it does not depend on a debugfs mount).
 * A missing debugfs is not fatal.
 */
int amdoss_identity_init(void)
{
	int ret;

	ret = sysfs_create_file(&THIS_MODULE->mkobj.kobj,
				&amdoss_identity_attr.attr);
	if (ret)
		return ret;

#if IS_ENABLED(CONFIG_DEBUG_FS)
	amdoss_identity_dbgfs_create();
#endif

	return 0;
}

/**
 * amdoss_identity_exit - remove the driver-identity node.
 *
 * Removes both surfaces created by amdoss_identity_init(): the debugfs
 * directory (recursively) and the sysfs module attribute.
 */
void amdoss_identity_exit(void)
{
#if IS_ENABLED(CONFIG_DEBUG_FS)
	debugfs_remove_recursive(amdoss_dbgfs_dir);
	amdoss_dbgfs_dir = NULL;
#endif

	sysfs_remove_file(&THIS_MODULE->mkobj.kobj,
			  &amdoss_identity_attr.attr);
}
