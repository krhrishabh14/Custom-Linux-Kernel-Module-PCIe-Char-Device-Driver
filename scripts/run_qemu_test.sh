#!/usr/bin/env bash
# Boot a small QEMU machine with an "edu" PCI device, load the module in it
# and run tests/test_driver. Nothing is loaded into the host's kernel.
#
# Needs qemu-system-x86_64, cpio and a static busybox.
# Optional variables:
#   KERNEL   kernel image matching the headers the module was built against
#   BUSYBOX  path to a statically linked busybox
set -euo pipefail
cd "$(dirname "$0")/.."

KDIR=${KDIR:-/lib/modules/$(uname -r)/build}
RELEASE=$(cat "$KDIR/include/config/kernel.release")
KERNEL=${KERNEL:-/boot/vmlinuz-$RELEASE}
BUSYBOX=${BUSYBOX:-$(command -v busybox || true)}
ACCEL=${ACCEL:-$([ -w /dev/kvm ] && echo kvm || echo tcg)}

for f in "$KERNEL" "$BUSYBOX" pcie_char_drv.ko tests/test_driver; do
	[ -r "$f" ] || { echo "missing or unreadable: '$f'" >&2; exit 2; }
done

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
root=$work/root
mkdir -p "$root"/{bin,dev,proc,sys}
cp "$BUSYBOX" "$root/bin/busybox"
cp pcie_char_drv.ko tests/test_driver "$root/"

cat > "$root/init" <<'INIT'
#!/bin/busybox sh
export PATH=/bin
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs dev /dev 2>/dev/null
result=FAIL
bdf=$(basename "$(dirname "$(grep -l 0x11e8 /sys/bus/pci/devices/*/device)")")
if insmod /pcie_char_drv.ko && /test_driver "$bdf" &&
   echo "$bdf" > /sys/bus/pci/drivers/pcie_char/bind &&
   [ -c /dev/pcie_char_edu0 ] && rmmod pcie_char_drv &&
   [ ! -e /dev/pcie_char_dev ] && [ ! -e /dev/pcie_char_edu0 ] &&
   insmod /pcie_char_drv.ko && rmmod pcie_char_drv; then
	result=PASS
fi
dmesg | grep pcie_char
# Any kernel complaint fails the run, even if every check passed.
if dmesg | grep -E 'BUG|WARNING:|Oops|Call Trace|stopped responding'; then
	result=FAIL
fi
echo "QEMU-TEST-RESULT: $result"
poweroff -f
INIT
chmod +x "$root/init"
(cd "$root" && find . | cpio -o -H newc --quiet | gzip -1) > "$work/initrd.gz"

timeout "${TIMEOUT:-180}" qemu-system-x86_64 ${QEMU_ARGS:-} \
	-accel "$ACCEL" -m 512 -smp 2 -nographic -no-reboot -nic none \
	-device edu -kernel "$KERNEL" -initrd "$work/initrd.gz" \
	-append "console=ttyS0 quiet panic=-1" | tee "$work/log"

grep -q 'QEMU-TEST-RESULT: PASS' "$work/log"
