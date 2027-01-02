# Linux Character Device Driver with PCIe Support

A Linux kernel module in C with two parts: a character device backed by a 4 KB kernel buffer, and a PCI driver that moves data by DMA and handles interrupts.

The PCI part drives QEMU's [`edu` device](https://www.qemu.org/docs/master/specs/edu.html), a virtual PCI card made for learning. It has not been used with physical hardware.

## What it does

| Device | Backed by | Needs hardware |
| --- | --- | --- |
| `/dev/pcie_char_dev` | 4 KB kernel buffer | No |
| `/dev/pcie_char_edu0` | 4 KB of memory on the PCI device | QEMU `edu` device |

- Both support `open`, `read`, `write`, `lseek` and `ioctl`, and continue from the current file position
- A mutex protects each device, so a reader never sees two writers' data mixed
- The PCI driver maps the device's registers, transfers data by DMA and waits for an MSI interrupt
- Removing the device while a file is open is safe: later calls fail with `ENODEV`

## ioctl commands

Defined in `pcie_char_ioctl.h`.

| Command | Device | Effect |
| --- | --- | --- |
| `PCIE_CHAR_IOC_RESET` | both | Fill the buffer with zeros |
| `PCIE_CHAR_IOC_INFO` | PCI | Read the device ID and the interrupt and DMA counts |
| `PCIE_CHAR_IOC_FACTORIAL` | PCI | Have the device compute n! for n up to 12 |
| `PCIE_CHAR_IOC_TEST_IRQ` | PCI | Raise an interrupt and wait for it |

## Test it safely

`make test` builds the module, boots a small QEMU machine with an `edu` device and runs the tests there. Nothing is loaded into your own kernel.

You need Linux 6.4 or newer with matching kernel headers, plus `qemu-system-x86`, `busybox-static` and `cpio`.

```bash
make test
```

If the kernel image in `/boot` is only readable by root, copy it and pass the copy: `KERNEL=./vmlinuz make test`.

The tests cover reads, writes, file positions, bad pointers, four concurrent writers, DMA, interrupts, unbinding with an open file, and loading the module twice. They last passed on Ubuntu's 7.0 kernel in QEMU 10.2.

## Load it yourself

Use a virtual machine, because a faulty kernel module can crash the system. Start QEMU with `-device edu` to get the PCI device.

```bash
make
sudo insmod pcie_char_drv.ko
echo "hello" | sudo tee /dev/pcie_char_dev
sudo head -c 5 /dev/pcie_char_dev
sudo rmmod pcie_char_drv
```

## Files

- `pcie_char_main.c`: module setup and the buffer device
- `pcie_char_pci.c`: the PCI driver
- `tests/test_driver.c`, `scripts/run_qemu_test.sh`: the tests

## Known limits

- Each PCI transfer waits for the previous one, and moves at most 4 KB
- No `mmap`, `poll` or power management

## Author

**Hrishabh Kumar** · [GitHub](https://github.com/krhrishabh14) · [LinkedIn](https://www.linkedin.com/in/hrishabh-kumar-01b941282)
