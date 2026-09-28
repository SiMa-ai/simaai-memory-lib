// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2026 Sima ai
 */

/* Verifies segment allocation failure cleanup and successful release. */

#include "simaai_memory.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/simaai/simaai_memory_ioctl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

#define TEST_FD 42
#define TEST_SEGMENT_COUNT 3u

enum test_scenario {
	FAIL_FIRST_CONTEXT,
	FAIL_LATER_CONTEXT,
	OPEN_FAILURE,
	ALLOC_IOCTL_FAILURE,
	ALLOC_SUCCESS,
};

static uint32_t segment_sizes[TEST_SEGMENT_COUNT] = {4096, 8192, 12288};
static const uint64_t physical_addresses[TEST_SEGMENT_COUNT] = {
	0x12340000,
	0x23450000,
	0x34560000,
};

static enum test_scenario scenario;
static unsigned int context_calloc_calls;
static unsigned int successful_callocs;
static unsigned int free_calls;
static unsigned int open_calls;
static unsigned int alloc_ioctl_calls;
static unsigned int free_ioctl_calls;
static unsigned int freed_segment_count;
static uint64_t freed_physical_addresses[TEST_SEGMENT_COUNT];
static int bad_open;

/* Linker wrappers inject failures and record userspace and driver cleanup. */
void *__real_calloc(size_t count, size_t size);
void __real_free(void *pointer);

void *__wrap_calloc(size_t count, size_t size)
{
	void *pointer;

	/* Contexts use calloc(1, ...); count only those calls for fault injection. */
	if (count == 1) {
		context_calloc_calls++;
		if ((scenario == FAIL_FIRST_CONTEXT && context_calloc_calls == 1) ||
		    (scenario == FAIL_LATER_CONTEXT && context_calloc_calls == 2)) {
			errno = ENOMEM;
			return NULL;
		}
	}

	pointer = __real_calloc(count, size);
	if (pointer)
		successful_callocs++;
	return pointer;
}

void __wrap_free(void *pointer)
{
	if (pointer)
		free_calls++;
	__real_free(pointer);
}

int __wrap_open(const char *path, int flags, ...)
{
	open_calls++;
	if (strcmp(path, "/dev/simaai-mem") != 0 || flags != (O_RDWR | O_SYNC))
		bad_open = 1;
	if (scenario == OPEN_FAILURE) {
		errno = EACCES;
		return -1;
	}
	return TEST_FD;
}

int __wrap_ioctl(int descriptor, unsigned long request, ...)
{
	void *argument;
	va_list arguments;

	va_start(arguments, request);
	argument = va_arg(arguments, void *);
	va_end(arguments);

	if (descriptor != TEST_FD) {
		errno = EBADF;
		return -1;
	}

	if (request == SIMAAI_IOC_MEM_ALLOC_COHERENT) {
		struct simaai_alloc_args *alloc_args = argument;
		unsigned int index;

		alloc_ioctl_calls++;
		if (scenario == ALLOC_IOCTL_FAILURE) {
			errno = EIO;
			return -1;
		}

		for (index = 0; index < alloc_args->num_of_segments; index++) {
			alloc_args->phys_addr[index] = physical_addresses[index];
			alloc_args->bus_addr[index] = physical_addresses[index] + 0x1000;
			alloc_args->offset[index] = index * 64;
		}
		return 0;
	}

	if (request == SIMAAI_IOC_MEM_FREE) {
		struct simaai_free_args *free_args = argument;
		unsigned int index;

		free_ioctl_calls++;
		freed_segment_count = free_args->num_of_segments;
		for (index = 0; index < free_args->num_of_segments; index++)
			freed_physical_addresses[index] = free_args->phys_addr[index];

		return 0;
	}

	errno = EINVAL;
	return -1;
}

static int check_userspace_cleanup(void)
{
	if (free_calls != successful_callocs) {
		fprintf(stderr, "userspace allocation leak: %u allocations, %u frees\n",
			successful_callocs, free_calls);
		return 1;
	}
	return 0;
}

static int check_common_state(void)
{
	if (open_calls != 1 || bad_open) {
		fprintf(stderr, "expected one valid device open, got %u\n", open_calls);
		return 1;
	}
	if (alloc_ioctl_calls != 1) {
		fprintf(stderr, "expected one allocation ioctl, got %u\n", alloc_ioctl_calls);
		return 1;
	}
	return check_userspace_cleanup();
}

static int check_no_driver_interaction(void)
{
	if (open_calls != 0 || alloc_ioctl_calls != 0 || free_ioctl_calls != 0) {
		fprintf(stderr,
			"context allocation failure touched the driver: %u opens, %u alloc, %u free\n",
			open_calls, alloc_ioctl_calls, free_ioctl_calls);
		return 1;
	}
	return 0;
}

static int check_driver_free(void)
{
	unsigned int index;

	/* Free must return every physical address reported by the allocation ioctl. */
	if (free_ioctl_calls != 1 || freed_segment_count != TEST_SEGMENT_COUNT) {
		fprintf(stderr, "expected one %u-segment free ioctl, got %u with %u segments\n",
			TEST_SEGMENT_COUNT, free_ioctl_calls, freed_segment_count);
		return 1;
	}
	for (index = 0; index < TEST_SEGMENT_COUNT; index++) {
		if (freed_physical_addresses[index] != physical_addresses[index]) {
			fprintf(stderr, "physical address %u was not returned to the driver\n", index);
			return 1;
		}
	}
	return 0;
}

static int run_failed_context_allocation(void)
{
	simaai_memory_t **memory;

	errno = 0;
	memory = simaai_memory_alloc_segments(segment_sizes,
					      TEST_SEGMENT_COUNT,
					      SIMAAI_MEM_TARGET_GENERIC);
	if (memory) {
		fprintf(stderr, "segment allocation unexpectedly succeeded\n");
		return 1;
	}
	if (errno != ENOMEM) {
		fprintf(stderr, "expected ENOMEM, got %d\n", errno);
		return 1;
	}
	return check_no_driver_interaction() || check_userspace_cleanup();
}

static int run_open_failure(void)
{
	simaai_memory_t **memory;

	errno = 0;
	memory = simaai_memory_alloc_segments(segment_sizes,
					      TEST_SEGMENT_COUNT,
					      SIMAAI_MEM_TARGET_GENERIC);
	if (memory) {
		fprintf(stderr, "segment allocation unexpectedly succeeded\n");
		return 1;
	}
	if (errno != EACCES) {
		fprintf(stderr, "expected EACCES, got %d\n", errno);
		return 1;
	}
	if (open_calls != 1 || bad_open || alloc_ioctl_calls != 0 || free_ioctl_calls != 0) {
		fprintf(stderr,
			"open failure touched the driver incorrectly: %u opens, %u alloc, %u free\n",
			open_calls, alloc_ioctl_calls, free_ioctl_calls);
		return 1;
	}
	return check_userspace_cleanup();
}

static int run_alloc_ioctl_failure(void)
{
	simaai_memory_t **memory;

	errno = 0;
	memory = simaai_memory_alloc_segments(segment_sizes,
					      TEST_SEGMENT_COUNT,
					      SIMAAI_MEM_TARGET_GENERIC);
	if (memory) {
		fprintf(stderr, "segment allocation unexpectedly succeeded\n");
		return 1;
	}
	if (errno != EIO) {
		fprintf(stderr, "expected EIO, got %d\n", errno);
		return 1;
	}
	if (free_ioctl_calls != 0) {
		fprintf(stderr, "allocation ioctl failure triggered a free ioctl\n");
		return 1;
	}
	return check_common_state();
}

static int run_success(void)
{
	simaai_memory_t **memory;
	unsigned int index;

	memory = simaai_memory_alloc_segments(segment_sizes,
					      TEST_SEGMENT_COUNT,
					      SIMAAI_MEM_TARGET_GENERIC);
	if (!memory) {
		perror("segment allocation failed");
		return 1;
	}
	for (index = 0; index < TEST_SEGMENT_COUNT; index++) {
		if (simaai_memory_get_phys(memory[index]) != physical_addresses[index] ||
		    simaai_memory_get_size(memory[index]) != segment_sizes[index]) {
			fprintf(stderr, "segment %u metadata does not match the allocation ioctl\n", index);
			return 1;
		}
	}

	simaai_memory_free_segments(memory, TEST_SEGMENT_COUNT);
	return check_driver_free() || check_common_state();
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s first-context|later-context|open-failure|ioctl-failure|success\n",
			argv[0]);
		return 2;
	}

	if (strcmp(argv[1], "first-context") == 0)
		scenario = FAIL_FIRST_CONTEXT;
	else if (strcmp(argv[1], "later-context") == 0)
		scenario = FAIL_LATER_CONTEXT;
	else if (strcmp(argv[1], "open-failure") == 0)
		scenario = OPEN_FAILURE;
	else if (strcmp(argv[1], "ioctl-failure") == 0)
		scenario = ALLOC_IOCTL_FAILURE;
	else if (strcmp(argv[1], "success") == 0)
		scenario = ALLOC_SUCCESS;
	else {
		fprintf(stderr, "unknown scenario: %s\n", argv[1]);
		return 2;
	}

	if (scenario == FAIL_FIRST_CONTEXT || scenario == FAIL_LATER_CONTEXT)
		return run_failed_context_allocation();
	if (scenario == OPEN_FAILURE)
		return run_open_failure();
	if (scenario == ALLOC_IOCTL_FAILURE)
		return run_alloc_ioctl_failure();
	return run_success();
}
