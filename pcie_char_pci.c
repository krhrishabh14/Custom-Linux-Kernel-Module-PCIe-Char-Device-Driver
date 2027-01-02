// SPDX-License-Identifier: GPL-2.0
/*
 * PCI driver for QEMU's "edu" teaching device (1234:11e8). Each device found
 * becomes /dev/pcie_char_eduN. Reads and writes move data to and from the
 * 4 KB of memory on the device by DMA, and completion is signalled by MSI.
 *
 * Register layout: https://www.qemu.org/docs/master/specs/edu.html
 */
#include <linux/cdev.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "pcie_char.h"

#define EDU_VENDOR_ID		0x1234
#define EDU_DEVICE_ID		0x11e8

#define EDU_REG_ID		0x00
#define EDU_REG_LIVENESS	0x04
#define EDU_REG_FACTORIAL	0x08
#define EDU_REG_STATUS		0x20
#define EDU_REG_IRQ_STATUS	0x24
#define EDU_REG_IRQ_RAISE	0x60
#define EDU_REG_IRQ_ACK		0x64
#define EDU_REG_DMA_SRC		0x80
#define EDU_REG_DMA_DST		0x88
#define EDU_REG_DMA_COUNT	0x90
#define EDU_REG_DMA_CMD		0x98

#define EDU_ID_MASK		0x0000ffff
#define EDU_ID_VALUE		0x000000ed
#define EDU_STATUS_IRQ_ON_FACT	0x80

#define EDU_DMA_START		BIT(0)
#define EDU_DMA_FROM_DEVICE	BIT(1)
#define EDU_DMA_IRQ		BIT(2)
#define EDU_DMA_MEM		0x40000	/* device address of its 4 KB memory */

#define EDU_IRQ_FACTORIAL	0x001
#define EDU_IRQ_TEST		0x002	/* raised only by our own ioctl */
#define EDU_IRQ_DMA		0x100

#define EDU_FACTORIAL_MAX	12	/* 13! does not fit in 32 bits */
#define EDU_TIMEOUT		msecs_to_jiffies(5000)

struct edu_dev {
	struct device dev;	/* owns this structure's lifetime */
	struct cdev cdev;
	struct pci_dev *pdev;
	void __iomem *regs;
	void *dma_buf;
	dma_addr_t dma_addr;

	/*
	 * Serialises every operation on the device. Also protects dma_buf and
	 * dead, so remove() cannot pull the hardware away in mid-operation.
	 */
	struct mutex lock;
	bool dead;		/* removed, or stopped responding */
	u32 dma_count;

	struct completion fact_done;
	struct completion dma_done;
	struct completion test_done;
	atomic_t irq_count;
};

static DEFINE_IDA(edu_ida);

static irqreturn_t edu_irq(int irq, void *data)
{
	struct edu_dev *edu = data;
	u32 status = ioread32(edu->regs + EDU_REG_IRQ_STATUS);

	if (!status)
		return IRQ_NONE;

	iowrite32(status, edu->regs + EDU_REG_IRQ_ACK);
	atomic_inc(&edu->irq_count);

	if (status & EDU_IRQ_FACTORIAL)
		complete(&edu->fact_done);
	if (status & EDU_IRQ_DMA)
		complete(&edu->dma_done);
	if (status & EDU_IRQ_TEST)
		complete(&edu->test_done);
	return IRQ_HANDLED;
}

/*
 * The wait is deliberately not interruptible: returning early would let the
 * next caller reuse dma_buf while the device is still accessing it.
 */
static int edu_wait(struct edu_dev *edu, struct completion *done)
{
	if (wait_for_completion_timeout(done, EDU_TIMEOUT))
		return 0;

	dev_err(&edu->pdev->dev, "device stopped responding\n");
	pci_clear_master(edu->pdev);	/* no late DMA into our buffer */
	edu->dead = true;
	return -EIO;
}

/* Copy len bytes between dma_buf and device memory at the same offset. */
static int edu_dma(struct edu_dev *edu, size_t off, size_t len, bool from_dev)
{
	u64 host = edu->dma_addr + off;
	u64 card = EDU_DMA_MEM + off;
	u32 cmd = EDU_DMA_START | EDU_DMA_IRQ;
	int ret;

	if (from_dev)
		cmd |= EDU_DMA_FROM_DEVICE;

	reinit_completion(&edu->dma_done);
	/* Addresses fit in 32 bits (the DMA mask is 28), so 32-bit writes do. */
	iowrite32(from_dev ? card : host, edu->regs + EDU_REG_DMA_SRC);
	iowrite32(from_dev ? host : card, edu->regs + EDU_REG_DMA_DST);
	iowrite32(len, edu->regs + EDU_REG_DMA_COUNT);
	iowrite32(cmd, edu->regs + EDU_REG_DMA_CMD);

	ret = edu_wait(edu, &edu->dma_done);
	if (!ret)
		edu->dma_count++;
	return ret;
}

static int edu_lock(struct edu_dev *edu)
{
	if (mutex_lock_interruptible(&edu->lock))
		return -ERESTARTSYS;
	if (edu->dead) {
		mutex_unlock(&edu->lock);
		return -ENODEV;
	}
	return 0;
}

static int edu_open(struct inode *inode, struct file *filp)
{
	/* The cdev holds a reference on edu->dev for as long as we are open. */
	filp->private_data = container_of(inode->i_cdev, struct edu_dev, cdev);
	return 0;
}

static ssize_t edu_read(struct file *filp, char __user *ubuf, size_t len,
			loff_t *pos)
{
	struct edu_dev *edu = filp->private_data;
	ssize_t ret;

	if (*pos >= PCIE_CHAR_BUF_SIZE || !len)
		return 0;
	len = min_t(size_t, len, PCIE_CHAR_BUF_SIZE - *pos);

	ret = edu_lock(edu);
	if (ret)
		return ret;
	ret = edu_dma(edu, *pos, len, true);
	if (!ret && copy_to_user(ubuf, edu->dma_buf + *pos, len))
		ret = -EFAULT;
	mutex_unlock(&edu->lock);
	if (ret)
		return ret;

	*pos += len;
	return len;
}

static ssize_t edu_write(struct file *filp, const char __user *ubuf,
			 size_t len, loff_t *pos)
{
	struct edu_dev *edu = filp->private_data;
	ssize_t ret;

	if (!len)
		return 0;
	if (*pos >= PCIE_CHAR_BUF_SIZE)
		return -ENOSPC;
	len = min_t(size_t, len, PCIE_CHAR_BUF_SIZE - *pos);

	ret = edu_lock(edu);
	if (ret)
		return ret;
	if (copy_from_user(edu->dma_buf + *pos, ubuf, len))
		ret = -EFAULT;
	else
		ret = edu_dma(edu, *pos, len, false);
	mutex_unlock(&edu->lock);
	if (ret)
		return ret;

	*pos += len;
	return len;
}

static loff_t edu_llseek(struct file *filp, loff_t off, int whence)
{
	return fixed_size_llseek(filp, off, whence, PCIE_CHAR_BUF_SIZE);
}

static int edu_factorial(struct edu_dev *edu, u32 __user *uarg)
{
	u32 n;
	int ret;

	if (get_user(n, uarg))
		return -EFAULT;
	if (n > EDU_FACTORIAL_MAX)
		return -EINVAL;

	reinit_completion(&edu->fact_done);
	iowrite32(EDU_STATUS_IRQ_ON_FACT, edu->regs + EDU_REG_STATUS);
	iowrite32(n, edu->regs + EDU_REG_FACTORIAL);
	ret = edu_wait(edu, &edu->fact_done);
	if (ret)
		return ret;
	return put_user(ioread32(edu->regs + EDU_REG_FACTORIAL), uarg);
}

static long edu_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct edu_dev *edu = filp->private_data;
	void __user *uarg = (void __user *)arg;
	struct pcie_char_info info = {};
	long ret;

	ret = edu_lock(edu);
	if (ret)
		return ret;

	switch (cmd) {
	case PCIE_CHAR_IOC_RESET:
		memset(edu->dma_buf, 0, PCIE_CHAR_BUF_SIZE);
		ret = edu_dma(edu, 0, PCIE_CHAR_BUF_SIZE, false);
		break;
	case PCIE_CHAR_IOC_INFO:
		info.device_id = ioread32(edu->regs + EDU_REG_ID);
		info.irq_count = atomic_read(&edu->irq_count);
		info.dma_count = edu->dma_count;
		if (copy_to_user(uarg, &info, sizeof(info)))
			ret = -EFAULT;
		break;
	case PCIE_CHAR_IOC_FACTORIAL:
		ret = edu_factorial(edu, uarg);
		break;
	case PCIE_CHAR_IOC_TEST_IRQ:
		reinit_completion(&edu->test_done);
		iowrite32(EDU_IRQ_TEST, edu->regs + EDU_REG_IRQ_RAISE);
		ret = edu_wait(edu, &edu->test_done);
		break;
	default:
		ret = -ENOTTY;
	}

	mutex_unlock(&edu->lock);
	return ret;
}

static const struct file_operations edu_fops = {
	.owner		= THIS_MODULE,
	.open		= edu_open,
	.read		= edu_read,
	.write		= edu_write,
	.llseek		= edu_llseek,
	.unlocked_ioctl	= edu_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
};

/* Runs when the last reference goes: after remove() and the last close(). */
static void edu_release_dev(struct device *dev)
{
	struct edu_dev *edu = container_of(dev, struct edu_dev, dev);

	ida_free(&edu_ida, MINOR(dev->devt) - MINOR(pcie_char_devt) - 1);
	kfree(edu);
}

/* Confirm that the registers behave like an edu device. */
static int edu_check_hw(struct edu_dev *edu)
{
	u32 id = ioread32(edu->regs + EDU_REG_ID);
	u32 probe = 0x12345678;

	if ((id & EDU_ID_MASK) != EDU_ID_VALUE)
		return -ENODEV;
	iowrite32(probe, edu->regs + EDU_REG_LIVENESS);
	if (ioread32(edu->regs + EDU_REG_LIVENESS) != ~probe)
		return -ENODEV;
	return 0;
}

static int edu_probe(struct pci_dev *pdev, const struct pci_device_id *ent)
{
	struct edu_dev *edu;
	int id, ret;

	edu = kzalloc(sizeof(*edu), GFP_KERNEL);
	if (!edu)
		return -ENOMEM;

	id = ida_alloc_max(&edu_ida, PCIE_CHAR_MAX_PCI - 1, GFP_KERNEL);
	if (id < 0) {
		kfree(edu);
		return id;
	}

	edu->pdev = pdev;
	mutex_init(&edu->lock);
	init_completion(&edu->fact_done);
	init_completion(&edu->dma_done);
	init_completion(&edu->test_done);

	/* From here on, put_device() is what frees edu and its id. */
	device_initialize(&edu->dev);
	edu->dev.class = pcie_char_class;
	edu->dev.parent = &pdev->dev;
	edu->dev.devt = MKDEV(MAJOR(pcie_char_devt),
			      MINOR(pcie_char_devt) + 1 + id);
	edu->dev.release = edu_release_dev;
	ret = dev_set_name(&edu->dev, "pcie_char_edu%d", id);
	if (ret)
		goto err_put;

	ret = pci_enable_device(pdev);
	if (ret)
		goto err_put;

	ret = pci_request_regions(pdev, KBUILD_MODNAME);
	if (ret)
		goto err_disable;

	edu->regs = pci_iomap(pdev, 0, 0);
	if (!edu->regs) {
		ret = -ENOMEM;
		goto err_regions;
	}

	ret = edu_check_hw(edu);
	if (ret) {
		dev_err(&pdev->dev, "unexpected register contents\n");
		goto err_unmap;
	}

	/* The device only drives 28 address bits. */
	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(28));
	if (ret)
		goto err_unmap;

	edu->dma_buf = dma_alloc_coherent(&pdev->dev, PCIE_CHAR_BUF_SIZE,
					  &edu->dma_addr, GFP_KERNEL);
	if (!edu->dma_buf) {
		ret = -ENOMEM;
		goto err_unmap;
	}

	pci_set_master(pdev);	/* needed for both DMA and MSI */

	ret = pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_ALL_TYPES);
	if (ret < 0)
		goto err_dma;

	ret = request_irq(pci_irq_vector(pdev, 0), edu_irq, IRQF_SHARED,
			  KBUILD_MODNAME, edu);
	if (ret)
		goto err_vectors;

	pci_set_drvdata(pdev, edu);

	/* Last step: user space can reach the device as soon as this returns. */
	cdev_init(&edu->cdev, &edu_fops);
	edu->cdev.owner = THIS_MODULE;
	ret = cdev_device_add(&edu->cdev, &edu->dev);
	if (ret)
		goto err_irq;

	dev_info(&pdev->dev, "ready as /dev/%s (%s)\n", dev_name(&edu->dev),
		 pdev->msi_enabled ? "MSI" : "legacy interrupt");
	return 0;

err_irq:
	free_irq(pci_irq_vector(pdev, 0), edu);
err_vectors:
	pci_free_irq_vectors(pdev);
err_dma:
	pci_clear_master(pdev);
	dma_free_coherent(&pdev->dev, PCIE_CHAR_BUF_SIZE, edu->dma_buf,
			  edu->dma_addr);
err_unmap:
	pci_iounmap(pdev, edu->regs);
err_regions:
	pci_release_regions(pdev);
err_disable:
	pci_disable_device(pdev);
err_put:
	put_device(&edu->dev);
	return ret;
}

static void edu_remove(struct pci_dev *pdev)
{
	struct edu_dev *edu = pci_get_drvdata(pdev);

	cdev_device_del(&edu->cdev, &edu->dev);	/* no new opens */

	/* Wait for a running operation; later ones on open files see -ENODEV. */
	mutex_lock(&edu->lock);
	edu->dead = true;
	mutex_unlock(&edu->lock);

	free_irq(pci_irq_vector(pdev, 0), edu);
	pci_free_irq_vectors(pdev);
	pci_clear_master(pdev);
	dma_free_coherent(&pdev->dev, PCIE_CHAR_BUF_SIZE, edu->dma_buf,
			  edu->dma_addr);
	pci_iounmap(pdev, edu->regs);
	pci_release_regions(pdev);
	pci_disable_device(pdev);
	put_device(&edu->dev);
}

static const struct pci_device_id edu_ids[] = {
	{ PCI_DEVICE(EDU_VENDOR_ID, EDU_DEVICE_ID) },
	{ }
};
MODULE_DEVICE_TABLE(pci, edu_ids);

static struct pci_driver edu_driver = {
	.name		= "pcie_char",
	.id_table	= edu_ids,
	.probe		= edu_probe,
	.remove		= edu_remove,
};

int pcie_char_pci_register(void)
{
	return pci_register_driver(&edu_driver);
}

void pcie_char_pci_unregister(void)
{
	pci_unregister_driver(&edu_driver);
}
