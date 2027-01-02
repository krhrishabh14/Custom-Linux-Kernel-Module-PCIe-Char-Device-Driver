// SPDX-License-Identifier: GPL-2.0
/*
 * Module setup, and /dev/pcie_char_dev: a character device backed by a 4 KB
 * kernel buffer. It needs no hardware. The PCI half is in pcie_char_pci.c.
 */
#include <linux/cdev.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "pcie_char.h"

dev_t pcie_char_devt;
struct class *pcie_char_class;

static struct cdev buf_cdev;
static char *kernel_buf;
static DEFINE_MUTEX(buf_lock);	/* protects kernel_buf */

static ssize_t buf_read(struct file *filp, char __user *ubuf, size_t len,
			loff_t *pos)
{
	ssize_t ret;

	if (mutex_lock_interruptible(&buf_lock))
		return -ERESTARTSYS;
	ret = simple_read_from_buffer(ubuf, len, pos, kernel_buf,
				      PCIE_CHAR_BUF_SIZE);
	mutex_unlock(&buf_lock);
	return ret;
}

static ssize_t buf_write(struct file *filp, const char __user *ubuf,
			 size_t len, loff_t *pos)
{
	ssize_t ret;

	if (!len)
		return 0;
	if (*pos >= PCIE_CHAR_BUF_SIZE)
		return -ENOSPC;

	if (mutex_lock_interruptible(&buf_lock))
		return -ERESTARTSYS;
	ret = simple_write_to_buffer(kernel_buf, PCIE_CHAR_BUF_SIZE, pos, ubuf,
				     len);
	mutex_unlock(&buf_lock);
	return ret;
}

static loff_t buf_llseek(struct file *filp, loff_t off, int whence)
{
	return fixed_size_llseek(filp, off, whence, PCIE_CHAR_BUF_SIZE);
}

static long buf_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	if (cmd != PCIE_CHAR_IOC_RESET)
		return -ENOTTY;

	if (mutex_lock_interruptible(&buf_lock))
		return -ERESTARTSYS;
	memset(kernel_buf, 0, PCIE_CHAR_BUF_SIZE);
	mutex_unlock(&buf_lock);
	return 0;
}

static const struct file_operations buf_fops = {
	.owner		= THIS_MODULE,
	.read		= buf_read,
	.write		= buf_write,
	.llseek		= buf_llseek,
	.unlocked_ioctl	= buf_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
};

static int __init pcie_char_init(void)
{
	struct device *dev;
	int ret;

	kernel_buf = kzalloc(PCIE_CHAR_BUF_SIZE, GFP_KERNEL);
	if (!kernel_buf)
		return -ENOMEM;

	ret = alloc_chrdev_region(&pcie_char_devt, 0, PCIE_CHAR_MINORS,
				  PCIE_CHAR_NAME);
	if (ret)
		goto err_buf;

	pcie_char_class = class_create("pcie_char");
	if (IS_ERR(pcie_char_class)) {
		ret = PTR_ERR(pcie_char_class);
		goto err_region;
	}

	cdev_init(&buf_cdev, &buf_fops);
	buf_cdev.owner = THIS_MODULE;
	ret = cdev_add(&buf_cdev, pcie_char_devt, 1);
	if (ret)
		goto err_class;

	dev = device_create(pcie_char_class, NULL, pcie_char_devt, NULL,
			    PCIE_CHAR_NAME);
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		goto err_cdev;
	}

	ret = pcie_char_pci_register();
	if (ret)
		goto err_device;

	pr_info("pcie_char: loaded, major=%d\n", MAJOR(pcie_char_devt));
	return 0;

err_device:
	device_destroy(pcie_char_class, pcie_char_devt);
err_cdev:
	cdev_del(&buf_cdev);
err_class:
	class_destroy(pcie_char_class);
err_region:
	unregister_chrdev_region(pcie_char_devt, PCIE_CHAR_MINORS);
err_buf:
	kfree(kernel_buf);
	return ret;
}

static void __exit pcie_char_exit(void)
{
	pcie_char_pci_unregister();
	device_destroy(pcie_char_class, pcie_char_devt);
	cdev_del(&buf_cdev);
	class_destroy(pcie_char_class);
	unregister_chrdev_region(pcie_char_devt, PCIE_CHAR_MINORS);
	kfree(kernel_buf);
	pr_info("pcie_char: unloaded\n");
}

module_init(pcie_char_init);
module_exit(pcie_char_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Hrishabh Kumar");
MODULE_DESCRIPTION("Character device driver with a PCI driver for the QEMU edu device");
