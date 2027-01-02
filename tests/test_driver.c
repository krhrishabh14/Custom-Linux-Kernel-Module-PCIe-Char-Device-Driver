/* Exercises both character devices. Runs inside the QEMU test machine. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "pcie_char_ioctl.h"

#define BUF "/dev/pcie_char_dev"
#define EDU "/dev/pcie_char_edu0"
#define UNBIND "/sys/bus/pci/drivers/pcie_char/unbind"
#define SIZE PCIE_CHAR_BUF_SIZE

static int failures;
static void *volatile bad_ptr;	/* volatile, so the compiler does not object */

#define CHECK(cond) do {						\
	int ok_ = !!(cond);						\
	printf("%s: %s\n", ok_ ? "ok  " : "FAIL", #cond);		\
	failures += !ok_;						\
} while (0)

static int fails_with(long ret, int err)
{
	return ret == -1 && errno == err;
}

/* Behaviour that both devices share. */
static void test_common(const char *path)
{
	unsigned char out[SIZE], in[SIZE], zero[SIZE] = {0};
	int fd = open(path, O_RDWR);

	printf("-- %s\n", path);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	for (int i = 0; i < SIZE; i++)
		out[i] = (i * 7 + i / 256) & 0xff;

	CHECK(write(fd, out, SIZE) == SIZE);
	CHECK(fails_with(write(fd, out, 1), ENOSPC));
	CHECK(read(fd, in, SIZE) == 0);
	CHECK(lseek(fd, 0, SEEK_SET) == 0);
	CHECK(read(fd, in, SIZE) == SIZE && !memcmp(in, out, SIZE));

	/* A second write continues where the first one stopped. */
	lseek(fd, 100, SEEK_SET);
	CHECK(write(fd, "abc", 3) == 3 && write(fd, "def", 3) == 3);
	CHECK(pread(fd, in, 8, 99) == 8);
	CHECK(in[0] == out[99] && !memcmp(in + 1, "abcdef", 6) && in[7] == out[106]);

	/* Transfers are cut at the end of the buffer. */
	CHECK(pwrite(fd, "0123456789", 10, SIZE - 4) == 4);
	CHECK(pread(fd, in, 10, SIZE - 4) == 4 && !memcmp(in, "0123", 4));

	CHECK(fails_with(lseek(fd, SIZE + 1, SEEK_SET), EINVAL));
	CHECK(fails_with(pread(fd, bad_ptr, 16, 0), EFAULT));
	CHECK(fails_with(pwrite(fd, bad_ptr, 16, 0), EFAULT));
	CHECK(fails_with(ioctl(fd, _IO('P', 99)), ENOTTY));

	CHECK(ioctl(fd, PCIE_CHAR_IOC_RESET) == 0);
	CHECK(pread(fd, in, SIZE, 0) == SIZE && !memcmp(in, zero, SIZE));
	close(fd);
}

/* Each thread fills the whole buffer with one letter. */
struct writer { const char *path; char letter; int rounds; int errors; };

static void *write_rounds(void *arg)
{
	struct writer *w = arg;
	char data[SIZE], in[SIZE];
	int fd = open(w->path, O_RDWR);

	memset(data, w->letter, SIZE);
	for (int i = 0; i < w->rounds; i++) {
		if (pwrite(fd, data, SIZE, 0) != SIZE ||
		    pread(fd, in, SIZE, 0) != SIZE)
			w->errors++;
		/* With locking, a read never sees a mix of two writers. */
		for (int j = 1; j < SIZE; j++)
			if (in[j] != in[0]) {
				w->errors++;
				break;
			}
	}
	close(fd);
	return NULL;
}

static void test_concurrent(const char *path, int rounds)
{
	struct writer w[4];
	pthread_t t[4];
	int errors = 0;

	printf("-- 4 concurrent writers on %s\n", path);
	for (int i = 0; i < 4; i++) {
		w[i] = (struct writer){ path, 'a' + i, rounds, 0 };
		pthread_create(&t[i], NULL, write_rounds, &w[i]);
	}
	for (int i = 0; i < 4; i++) {
		pthread_join(t[i], NULL);
		errors += w[i].errors;
	}
	CHECK(errors == 0);
}

static void test_edu(void)
{
	struct pcie_char_info a, b;
	__u32 n, want = 1;
	int fd = open(EDU, O_RDWR), good = 1;
	char c;

	printf("-- PCI features\n");
	CHECK(ioctl(fd, PCIE_CHAR_IOC_INFO, &a) == 0);
	CHECK((a.device_id & 0xffff) == 0xed);
	CHECK(a.dma_count > 0 && a.irq_count >= a.dma_count);

	CHECK(ioctl(fd, PCIE_CHAR_IOC_TEST_IRQ) == 0);
	CHECK(read(fd, &c, 1) == 1);
	CHECK(ioctl(fd, PCIE_CHAR_IOC_INFO, &b) == 0);
	CHECK(b.irq_count == a.irq_count + 2 && b.dma_count == a.dma_count + 1);

	for (__u32 i = 0; i <= 12; i++) {
		want *= i ? i : 1;
		n = i;
		if (ioctl(fd, PCIE_CHAR_IOC_FACTORIAL, &n) || n != want)
			good = 0;
	}
	CHECK(good && "factorials 0 to 12");
	n = 13;
	CHECK(fails_with(ioctl(fd, PCIE_CHAR_IOC_FACTORIAL, &n), EINVAL));
	CHECK(fails_with(ioctl(fd, PCIE_CHAR_IOC_FACTORIAL, NULL), EFAULT));
	close(fd);
}

/* Remove the PCI device's driver while a file is still open. */
static void test_unbind(const char *bdf)
{
	int fd = open(EDU, O_RDWR), ub = open(UNBIND, O_WRONLY);
	char c;

	printf("-- unbind %s with an open file\n", bdf);
	CHECK(fd >= 0 && ub >= 0);
	CHECK(write(ub, bdf, strlen(bdf)) == (ssize_t)strlen(bdf));
	CHECK(fails_with(read(fd, &c, 1), ENODEV));
	CHECK(fails_with(ioctl(fd, PCIE_CHAR_IOC_RESET), ENODEV));
	CHECK(access(EDU, F_OK) != 0);
	close(ub);
	close(fd);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	test_common(BUF);
	test_concurrent(BUF, 500);
	test_common(EDU);
	test_edu();
	test_concurrent(EDU, 5);
	if (argc > 1)
		test_unbind(argv[1]);
	printf("user tests: %d failure(s)\n", failures);
	return failures != 0;
}
