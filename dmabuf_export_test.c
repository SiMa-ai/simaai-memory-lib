// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2026 Sima ai
 */

/* Verifies DMA-BUF export validation, ioctl arguments, and fd ownership. */

#include "simaai_memory.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/simaai/simaai_memory_ioctl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef SIMAAI_IOC_MEM_EXPORT_DMABUF
#error "SiMaAI DMA-BUF export UAPI is required"
#endif

#define TEST_ALLOCATOR_FD 42
#define TEST_DMABUF_FD 84
#define TEST_PHYS_ADDR UINT64_C(0x12340000)
#define TEST_BUS_ADDR UINT64_C(0x22340000)
#define TEST_SIZE 8192

static unsigned int open_calls;
static unsigned int info_ioctl_calls;
static unsigned int export_ioctl_calls;
static unsigned int free_ioctl_calls;
static uint32_t expected_export_flags;
static int fail_export;
static int return_invalid_fd;
static int bad_request;
static int use_real_device;

/* Wrappers isolate API behavior; --device delegates to the board driver. */
int __real_open(const char *path, int flags, ...);
int __real_ioctl(int descriptor, unsigned long request, ...);

int __wrap_open(const char *path, int flags, ...)
{
	if (use_real_device)
		return __real_open(path, flags);

	open_calls++;
	if (strcmp(path, "/dev/simaai-mem") != 0 ||
	    flags != (O_RDWR | O_SYNC))
		bad_request = 1;
	return TEST_ALLOCATOR_FD;
}

int __wrap_ioctl(int descriptor, unsigned long request, ...)
{
	void *argument;
	va_list arguments;

	va_start(arguments, request);
	argument = va_arg(arguments, void *);
	va_end(arguments);

	if (use_real_device)
		return __real_ioctl(descriptor, request, argument);

	if (descriptor != TEST_ALLOCATOR_FD) {
		errno = EBADF;
		return -1;
	}

	if (request == SIMAAI_IOC_MEM_INFO) {
		struct simaai_memory_info *info = argument;

		info_ioctl_calls++;
		if (info->phys_addr != TEST_PHYS_ADDR)
			bad_request = 1;
		info->size = TEST_SIZE;
		info->bus_addr = TEST_BUS_ADDR;
		info->offset = 0;
		info->target = SIMAAI_MEM_TARGET_GENERIC;
		return 0;
	}

	if (request == SIMAAI_IOC_MEM_EXPORT_DMABUF) {
		struct simaai_export_dmabuf_args *args = argument;

		export_ioctl_calls++;
		if (args->phys_addr != TEST_PHYS_ADDR || args->size != TEST_SIZE ||
		    args->bus_addr != TEST_BUS_ADDR || args->flags != expected_export_flags ||
		    args->fd != -1)
			bad_request = 1;
		if (fail_export) {
			errno = ENOTTY;
			return -1;
		}
		args->fd = return_invalid_fd ? -1 : TEST_DMABUF_FD;
		return 0;
	}

	if (request == SIMAAI_IOC_MEM_FREE) {
		free_ioctl_calls++;
		return 0;
	}

	bad_request = 1;
	errno = EINVAL;
	return -1;
}

static int expect_invalid_arguments(simaai_memory_t *memory)
{
	unsigned int calls_before = export_ioctl_calls;

	errno = 0;
	if (simaai_memory_export_dmabuf_fd(NULL, 0) != -1 || errno != EINVAL) {
		fprintf(stderr, "NULL memory was not rejected with EINVAL\n");
		return 1;
	}
	errno = 0;
	if (simaai_memory_export_dmabuf_fd(memory, O_NONBLOCK) != -1 || errno != EINVAL) {
		fprintf(stderr, "unsupported flags were not rejected with EINVAL\n");
		return 1;
	}
	if (export_ioctl_calls != calls_before) {
		fprintf(stderr, "invalid arguments reached the export ioctl\n");
		return 1;
	}
	return 0;
}

static int expect_export(simaai_memory_t *memory, uint32_t flags)
{
	expected_export_flags = flags;
	fail_export = 0;
	return_invalid_fd = 0;
	if (simaai_memory_export_dmabuf_fd(memory, flags) != TEST_DMABUF_FD) {
		perror("DMA-BUF export failed");
		return 1;
	}
	return 0;
}

static int expect_unsupported_kernel(simaai_memory_t *memory)
{
	expected_export_flags = 0;
	fail_export = 1;
	errno = 0;
	if (simaai_memory_export_dmabuf_fd(memory, 0) != -1 || errno != ENOTTY) {
		fprintf(stderr, "export ioctl error was not preserved\n");
		return 1;
	}
	return 0;
}

static int expect_invalid_kernel_result(simaai_memory_t *memory)
{
	expected_export_flags = 0;
	fail_export = 0;
	return_invalid_fd = 1;
	errno = 0;
	if (simaai_memory_export_dmabuf_fd(memory, 0) != -1 || errno != EIO) {
		fprintf(stderr, "invalid descriptor result was not rejected with EIO\n");
		return 1;
	}
	return_invalid_fd = 0;
	return 0;
}

static int check_device_export(simaai_memory_t *memory, uint32_t flags)
{
	int descriptor_flags;
	int dmabuf_fd;
	int result = 0;

	dmabuf_fd = simaai_memory_export_dmabuf_fd(memory, flags);
	if (dmabuf_fd < 0) {
		perror("board DMA-BUF export failed");
		return 1;
	}

	descriptor_flags = fcntl(dmabuf_fd, F_GETFD);
	if (descriptor_flags < 0) {
		perror("exported DMA-BUF descriptor is invalid");
		result = 1;
	} else if (!!(descriptor_flags & FD_CLOEXEC) != !!(flags & O_CLOEXEC)) {
		fprintf(stderr, "exported DMA-BUF descriptor flags do not match request\n");
		result = 1;
	}
	if (close(dmabuf_fd) < 0) {
		perror("closing exported DMA-BUF failed");
		result = 1;
	}
	return result;
}

static int run_device_test(void)
{
	simaai_memory_t *memory;
	int result = 0;

	memory = simaai_memory_alloc(TEST_SIZE, SIMAAI_MEM_TARGET_GENERIC);
	if (!memory) {
		perror("board allocation failed");
		return 1;
	}

	result |= check_device_export(memory, 0);
	result |= check_device_export(memory, O_CLOEXEC);
	simaai_memory_free(memory);
	return result;
}

int main(int argc, char **argv)
{
	simaai_memory_t *memory;
	int result;

	if (argc == 2 && strcmp(argv[1], "--device") == 0) {
		use_real_device = 1;
		return run_device_test();
	}
	if (argc != 1) {
		fprintf(stderr, "usage: %s [--device]\n", argv[0]);
		return 2;
	}

	memory = simaai_memory_attach(TEST_PHYS_ADDR);
	if (!memory) {
		perror("memory attach failed");
		return 1;
	}

	result = expect_invalid_arguments(memory) ||
		 expect_export(memory, 0) ||
		 expect_export(memory, O_CLOEXEC) ||
		 expect_unsupported_kernel(memory) ||
		 expect_invalid_kernel_result(memory);
	simaai_memory_detach(memory);

	if (open_calls != 1 || info_ioctl_calls != 1 || export_ioctl_calls != 4 ||
	    free_ioctl_calls != 0 || bad_request) {
		fprintf(stderr, "unexpected device interaction counts or ioctl arguments\n");
		return 1;
	}
	return result;
}
