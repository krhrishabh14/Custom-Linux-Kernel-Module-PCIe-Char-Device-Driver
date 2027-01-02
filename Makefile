obj-m += pcie_char_drv.o
pcie_char_drv-y := pcie_char_main.o pcie_char_pci.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

.PHONY: all clean test

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

tests/test_driver: tests/test_driver.c pcie_char_ioctl.h
	$(CC) -static -pthread -O2 -Wall -Wextra -I. -o $@ $<

# Boots a throwaway QEMU machine; never loads the module on this computer.
test: all tests/test_driver
	KDIR=$(KDIR) ./scripts/run_qemu_test.sh

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f tests/test_driver
