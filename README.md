# Linux Character Device Driver

A small Linux kernel module in C that creates a character device backed by a 4 KB kernel buffer.

> **Status: the character device is written.** Despite the repository name, it does not talk to PCIe hardware yet. DMA, interrupts and `ioctl` are not implemented.

## What it does

- Registers a device number and creates `/dev/pcie_char_dev`
- Supports `open`, `read`, `write` and `release`
- Copies data safely with `copy_to_user` and `copy_from_user`
- Cleans up in reverse order if any setup step fails

## Build and try it

You need Linux 6.4 or newer with matching kernel headers. Use a virtual machine, because a faulty kernel module can crash the system.

```bash
make
sudo insmod pcie_char_drv.ko
echo "hello" | sudo tee /dev/pcie_char_dev
sudo head -c 5 /dev/pcie_char_dev
sudo rmmod pcie_char_drv
```

Run `sudo dmesg | tail` to see the driver's log messages.

## Known limits

- There is no locking, so simultaneous writers can overwrite each other
- Each write starts at the beginning of the buffer

## Next steps

- [ ] Add a mutex around the buffer
- [ ] Add an `ioctl` to reset the buffer
- [ ] Register a PCI driver and test it with a QEMU virtual device

## Author

**Hrishabh Kumar** · [GitHub](https://github.com/krhrishabh14) · [LinkedIn](https://www.linkedin.com/in/hrishabh-kumar-01b941282)
