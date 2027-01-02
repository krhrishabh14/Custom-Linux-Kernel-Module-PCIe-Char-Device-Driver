/* SPDX-License-Identifier: GPL-2.0 */
/* Declarations shared by the files that make up the module. */
#ifndef PCIE_CHAR_H
#define PCIE_CHAR_H

#include <linux/device.h>
#include <linux/types.h>

#include "pcie_char_ioctl.h"

#define PCIE_CHAR_NAME		"pcie_char_dev"
#define PCIE_CHAR_MAX_PCI	7
#define PCIE_CHAR_MINORS	(1 + PCIE_CHAR_MAX_PCI)	/* minor 0 is the buffer */

extern dev_t pcie_char_devt;
extern struct class *pcie_char_class;

int pcie_char_pci_register(void);
void pcie_char_pci_unregister(void);

#endif
