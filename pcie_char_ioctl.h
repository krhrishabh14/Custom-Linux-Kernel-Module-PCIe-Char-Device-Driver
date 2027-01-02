/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/* ioctl interface shared by the kernel module and user programs. */
#ifndef PCIE_CHAR_IOCTL_H
#define PCIE_CHAR_IOCTL_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define PCIE_CHAR_BUF_SIZE 4096

struct pcie_char_info {
	__u32 device_id;	/* identification register, 0xRRrr00ed */
	__u32 irq_count;	/* interrupts handled since probe */
	__u32 dma_count;	/* DMA transfers finished since probe */
	__u32 reserved;
};

#define PCIE_CHAR_IOC_MAGIC	'P'

/* Both devices: fill the 4 KB buffer with zeros. */
#define PCIE_CHAR_IOC_RESET	_IO(PCIE_CHAR_IOC_MAGIC, 1)
/* PCI device only. */
#define PCIE_CHAR_IOC_INFO	_IOR(PCIE_CHAR_IOC_MAGIC, 2, struct pcie_char_info)
/* In: n (0 to 12). Out: n!, computed by the device. */
#define PCIE_CHAR_IOC_FACTORIAL	_IOWR(PCIE_CHAR_IOC_MAGIC, 3, __u32)
/* Ask the device to raise an interrupt and wait until it is handled. */
#define PCIE_CHAR_IOC_TEST_IRQ	_IO(PCIE_CHAR_IOC_MAGIC, 4)

#endif
