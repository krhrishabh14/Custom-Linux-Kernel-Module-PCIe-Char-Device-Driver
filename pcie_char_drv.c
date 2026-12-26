#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/pci.h>

#define DEVICE_NAME "pcie_char_dev"
#define CLASS_NAME  "pcie_char"
#define BUF_SIZE    4096

static dev_t dev_num;
static struct cdev pcie_cdev;
static struct class *pcie_class;
static char *kernel_buf;

static int dev_open(struct inode *inodep, struct file *filep)
{
    pr_info("pcie_char_dev: device opened\n");
    return 0;
}

static int dev_release(struct inode *inodep, struct file *filep)
{
    pr_info("pcie_char_dev: device closed\n");
    return 0;
}

static ssize_t dev_read(struct file *filep, char __user *buf, size_t len, loff_t *offset)
{
    size_t bytes_to_read;

    if (*offset >= BUF_SIZE)
        return 0;

    bytes_to_read = min(len, (size_t)(BUF_SIZE - *offset));
    if (copy_to_user(buf, kernel_buf + *offset, bytes_to_read))
        return -EFAULT;

    *offset += bytes_to_read;
    return bytes_to_read;
}

static ssize_t dev_write(struct file *filep, const char __user *buf, size_t len, loff_t *offset)
{
    size_t bytes_to_write = min(len, (size_t)BUF_SIZE);

    if (copy_from_user(kernel_buf, buf, bytes_to_write))
        return -EFAULT;

    *offset = bytes_to_write;
    return bytes_to_write;
}

static const struct file_operations fops = {
    .owner   = THIS_MODULE,
    .open    = dev_open,
    .release = dev_release,
    .read    = dev_read,
    .write   = dev_write,
};

static int __init pcie_char_init(void)
{
    int ret;

    kernel_buf = kzalloc(BUF_SIZE, GFP_KERNEL);
    if (!kernel_buf)
        return -ENOMEM;

    ret = alloc_chrdev_region(&dev_num, 0, 1, DEVICE_NAME);
    if (ret < 0)
        goto err_buf;

    cdev_init(&pcie_cdev, &fops);
    ret = cdev_add(&pcie_cdev, dev_num, 1);
    if (ret < 0)
        goto err_chrdev;

    pcie_class = class_create(CLASS_NAME);
    if (IS_ERR(pcie_class)) {
        ret = PTR_ERR(pcie_class);
        goto err_cdev;
    }

    if (IS_ERR(device_create(pcie_class, NULL, dev_num, NULL, DEVICE_NAME))) {
        ret = -EINVAL;
        goto err_class;
    }

    pr_info("pcie_char_dev: registered major=%d minor=%d\n", MAJOR(dev_num), MINOR(dev_num));
    return 0;

err_class:
    class_destroy(pcie_class);
err_cdev:
    cdev_del(&pcie_cdev);
err_chrdev:
    unregister_chrdev_region(dev_num, 1);
err_buf:
    kfree(kernel_buf);
    return ret;
}

static void __exit pcie_char_exit(void)
{
    device_destroy(pcie_class, dev_num);
    class_destroy(pcie_class);
    cdev_del(&pcie_cdev);
    unregister_chrdev_region(dev_num, 1);
    kfree(kernel_buf);
    pr_info("pcie_char_dev: unloaded\n");
}

module_init(pcie_char_init);
module_exit(pcie_char_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Hrishabh Kumar");
MODULE_DESCRIPTION("PCIe Character Device Driver with safe user-space I/O");
