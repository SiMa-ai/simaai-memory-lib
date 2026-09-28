// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2026 Sima ai
 */

#ifndef SIMAAI_MEMORY_CACHE_H
#define SIMAAI_MEMORY_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIMAAI_CACHE_LINE_SIZE ((uintptr_t)64)

struct simaai_cache_range {
	uintptr_t first_line;
	uintptr_t last_line;
};

/*
 * Cache maintenance operates on whole lines. Build an inclusive line range so
 * an unaligned final byte is not skipped, and validate before doing arithmetic
 * so an invalid offset cannot wrap into a very large cache operation.
 */
static inline bool simaai_cache_range_init(struct simaai_cache_range *range,
		uintptr_t base, size_t allocation_size, size_t offset, size_t size)
{
	const uintptr_t line_mask = SIMAAI_CACHE_LINE_SIZE - 1;
	size_t available;
	uintptr_t first_byte;
	uintptr_t last_byte;

	if (!range || offset >= allocation_size)
		return false;

	available = allocation_size - offset;
	if (!size || size > available)
		size = available;

	if (base > UINTPTR_MAX - offset)
		return false;
	first_byte = base + offset;
	if (size - 1 > UINTPTR_MAX - first_byte)
		return false;
	last_byte = first_byte + size - 1;

	range->first_line = first_byte & ~line_mask;
	range->last_line = last_byte & ~line_mask;
	return true;
}

#endif /* SIMAAI_MEMORY_CACHE_H */
