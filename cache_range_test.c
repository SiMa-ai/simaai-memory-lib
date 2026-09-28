// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2026 Sima ai
 */

/* Verifies complete cache-line coverage and invalid-range rejection. */

#include "simaai_memory_cache.h"

#include <stdint.h>
#include <stdio.h>

static int expect_range(const char *name, uintptr_t base, size_t allocation_size,
		size_t offset, size_t size, uintptr_t first, uintptr_t last)
{
	struct simaai_cache_range range;

	if (!simaai_cache_range_init(&range, base, allocation_size, offset, size)) {
		fprintf(stderr, "%s: valid range was rejected\n", name);
		return 1;
	}
	if (range.first_line != first || range.last_line != last) {
		fprintf(stderr,
			"%s: got [0x%lx, 0x%lx], expected [0x%lx, 0x%lx]\n",
			name, (unsigned long)range.first_line,
			(unsigned long)range.last_line, (unsigned long)first,
			(unsigned long)last);
		return 1;
	}
	return 0;
}

static int expect_invalid(const char *name, uintptr_t base,
		size_t allocation_size, size_t offset, size_t size)
{
	struct simaai_cache_range range;

	if (simaai_cache_range_init(&range, base, allocation_size, offset, size)) {
		fprintf(stderr, "%s: invalid range was accepted\n", name);
		return 1;
	}
	return 0;
}

static int expect_missing_output(void)
{
	if (simaai_cache_range_init(NULL, 0x1000, 128, 0, 1)) {
		fprintf(stderr, "missing output: invalid range was accepted\n");
		return 1;
	}
	return 0;
}

int main(void)
{
	int result = 0;

	result |= expect_range("aligned line", 0x1000, 128, 0, 64,
			0x1000, 0x1000);
	result |= expect_range("unaligned byte", 0x1003, 128, 0, 1,
			0x1000, 0x1000);
	result |= expect_range("unaligned crossing", 0x1003, 128, 0, 64,
			0x1000, 0x1040);
	result |= expect_range("offset crossing", 0x1000, 128, 63, 2,
			0x1000, 0x1040);
	result |= expect_range("clipped end", 0x1000, 128, 96, 64,
			0x1040, 0x1040);
	result |= expect_range("zero means remainder", 0x1000, 128, 65, 0,
			0x1040, 0x1040);
	result |= expect_range("32-bit sum wrap", 0x1000, UINT32_MAX,
			UINT32_MAX - 31, 64, UINT64_C(0x100000fc0),
			UINT64_C(0x100000fc0));

	result |= expect_invalid("empty allocation", 0x1000, 0, 0, 0);
	result |= expect_invalid("offset at end", 0x1000, 128, 128, 1);
	result |= expect_invalid("offset beyond end", 0x1000, 128, 129, 1);
	result |= expect_invalid("offset overflow", UINTPTR_MAX - 31, 64, 32, 1);
	result |= expect_invalid("end overflow", UINTPTR_MAX - 31, 64, 0, 33);
	result |= expect_missing_output();

	return result;
}
