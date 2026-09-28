//SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2021 Sima ai
 */

#include "simaai_memory.h"
#include "simaai_memory_cache.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/simaai/simaai_memory_ioctl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef SIMAAI_IOC_MEM_EXPORT_DMABUF
#error "SiMaAI DMA-BUF export UAPI is required"
#endif

#define SIMAAI_ALLOCATOR	"/dev/simaai-mem"
struct simaai_memory_t {
        /* Virtual address of memory chunk */
        void *vaddr;
        /* Size of memory chunk */
        unsigned int size;
        /* Outstanding simaai_memory_map() calls */
        unsigned int map_count;
        /* Physical address of the memory chunk */
        uint64_t phys_addr;
        /* Bus address of the memory chunk */
        uint64_t bus_addr;
        /* Target allocation hardware */
        uint64_t target;
        /* Distance from the mapping base to this segment. */
        uint64_t offset;
};

/* map_count occupies existing padding, preserving the 48-byte LP64 layout. */
_Static_assert(sizeof(struct simaai_memory_t) == 48,
	       "simaai_memory_t requires the 48-byte LP64 ABI");
_Static_assert(offsetof(struct simaai_memory_t, vaddr) == 0,
	       "simaai_memory_t.vaddr ABI offset changed");
_Static_assert(offsetof(struct simaai_memory_t, size) == 8,
	       "simaai_memory_t.size ABI offset changed");
_Static_assert(offsetof(struct simaai_memory_t, map_count) == 12,
	       "simaai_memory_t.map_count ABI offset changed");
_Static_assert(offsetof(struct simaai_memory_t, phys_addr) == 16,
	       "simaai_memory_t.phys_addr ABI offset changed");
_Static_assert(offsetof(struct simaai_memory_t, bus_addr) == 24,
	       "simaai_memory_t.bus_addr ABI offset changed");
_Static_assert(offsetof(struct simaai_memory_t, target) == 32,
	       "simaai_memory_t.target ABI offset changed");
_Static_assert(offsetof(struct simaai_memory_t, offset) == 40,
	       "simaai_memory_t.offset ABI offset changed");

static int fd = -1;

/* Serialize all transitions of the per-context mapping state. */
static pthread_mutex_t map_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Preserve mapping state when munmap() fails. */
static int unmap_locked(simaai_memory_t *memory)
{
	if (!memory->vaddr) {
		memory->map_count = 0;
		return 0;
	}

	/* Match mmap's base and length, including the offset prefix. */
	if (munmap((uint8_t *)memory->vaddr - memory->offset,
		   memory->size + memory->offset) < 0)
		return -1;

	memory->vaddr = NULL;
	memory->map_count = 0;
	return 0;
}

simaai_memory_t *simaai_memory_alloc_flags(unsigned int size, int target, int flags)
{
	simaai_memory_t *memory;
	struct simaai_alloc_args alloc_args = {0};
	int ret;

	memory = calloc(1, sizeof(*memory));
	if (!memory)
		return NULL;

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		free(memory);
		return NULL;
	}

	alloc_args.num_of_segments = 1;
	alloc_args.size[0] = size;
	alloc_args.flags = flags;
	alloc_args.target = target;
	ret = ioctl(fd, SIMAAI_IOC_MEM_ALLOC_COHERENT, &alloc_args);

	if (ret < 0) {
		free(memory);
		return NULL;
	}

	memory->target = target;
	memory->offset = alloc_args.offset[0];
	memory->size = alloc_args.size[0];
	memory->phys_addr = alloc_args.phys_addr[0];
	memory->bus_addr = alloc_args.bus_addr[0];

	return memory;
}

simaai_memory_t *simaai_memory_alloc(unsigned int size, int target)
{
	return simaai_memory_alloc_flags(size, target, SIMAAI_MEM_FLAG_DEFAULT);
}

static void free_segment_contexts(struct simaai_memory_t **segments_memory,
		unsigned int num_of_segments)
{
	unsigned int iter;

	for (iter = 0; iter < num_of_segments; iter++)
		free(segments_memory[iter]);
}

simaai_memory_t **simaai_memory_alloc_segments_flags(uint32_t *segments, uint32_t num_of_segments,
		int target, int flags)
{
	simaai_memory_t **segments_memory;
	simaai_memory_t *memory;
	struct simaai_alloc_args alloc_args = {0};
	unsigned int iter;
	int saved_errno;

	if (num_of_segments > MAX_SEGMENTS)
		return NULL;

	segments_memory = calloc(num_of_segments, sizeof(*segments_memory));
	if (!segments_memory)
		return NULL;

	/* Allocate contexts first so a later failure cannot strand driver memory. */
	for (iter = 0; iter < num_of_segments; iter++) {
		segments_memory[iter] = calloc(1, sizeof(**segments_memory));
		if (!segments_memory[iter])
			goto err;
	}

	if (fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0)
		goto err;

	alloc_args.num_of_segments = num_of_segments;
	alloc_args.flags = flags;
	alloc_args.target = target;
	for (iter = 0; iter < num_of_segments; iter++)
		alloc_args.size[iter] = segments[iter];

	if (ioctl(fd, SIMAAI_IOC_MEM_ALLOC_COHERENT, &alloc_args) < 0)
		goto err;

	for (iter = 0; iter < num_of_segments; iter++) {
		memory = segments_memory[iter];
		memory->target = target;
		memory->offset = alloc_args.offset[iter];
		memory->size = alloc_args.size[iter];
		memory->phys_addr = alloc_args.phys_addr[iter];
		memory->bus_addr = alloc_args.bus_addr[iter];
	}

	return segments_memory;

err:
	/* Preserve the original error across userspace cleanup. */
	saved_errno = errno;
	free_segment_contexts(segments_memory, num_of_segments);
	free(segments_memory);
	errno = saved_errno;
	return NULL;
}

simaai_memory_t **simaai_memory_alloc_segments(uint32_t *segments, uint32_t num_of_segments, int target)
{
	return simaai_memory_alloc_segments_flags(segments, num_of_segments, target, SIMAAI_MEM_FLAG_DEFAULT);
}

simaai_memory_t *simaai_memory_attach(uint64_t phys_addr)
{
	simaai_memory_t *memory;
	struct simaai_memory_info info = {0};
	memory = calloc(1, sizeof(*memory));
	if (!memory)
		return NULL;

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		free(memory);
		return NULL;
	}

	info.phys_addr = phys_addr;
	if (ioctl(fd, SIMAAI_IOC_MEM_INFO, &info) < 0) {
		free(memory);
		return NULL;
	}

	memory->offset = info.offset;
	memory->target = info.target;
	memory->size = info.size;
	memory->phys_addr = info.phys_addr;
	memory->bus_addr = info.bus_addr;

	return memory;
}

int simaai_memory_export_dmabuf_fd(simaai_memory_t *memory, uint32_t flags)
{
	struct simaai_export_dmabuf_args args = {0};

	if (!memory || (flags & ~(uint32_t)O_CLOEXEC)) {
		errno = EINVAL;
		return -1;
	}

	if (fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);
	if (fd < 0)
		return -1;

	args.phys_addr = memory->phys_addr;
	args.flags = flags;
	args.fd = -1;
	args.size = memory->size;
	args.bus_addr = memory->bus_addr;

	if (ioctl(fd, SIMAAI_IOC_MEM_EXPORT_DMABUF, &args) < 0)
		return -1;
	if (args.fd < 0) {
		errno = EIO;
		return -1;
	}

	return args.fd;
}

void simaai_memory_detach(simaai_memory_t *memory)
{
	assert(memory);

	pthread_mutex_lock(&map_mutex);
	(void)unmap_locked(memory);
	pthread_mutex_unlock(&map_mutex);
	free(memory);
}

void simaai_memory_free(simaai_memory_t *memory)
{
	struct simaai_free_args free_args = {0};

	assert(memory);

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		return;
	}

	pthread_mutex_lock(&map_mutex);
	(void)unmap_locked(memory);
	pthread_mutex_unlock(&map_mutex);

	free_args.num_of_segments = 1;
	free_args.phys_addr[0] = memory->phys_addr;
	ioctl(fd, SIMAAI_IOC_MEM_FREE, &free_args);
	free(memory);
}

void simaai_memory_free_segments(simaai_memory_t **segments, unsigned int num_of_segments)
{
	struct simaai_free_args free_args = {0};
	unsigned int iter = 0;

	assert(segments);

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		return;
	}

	free_args.num_of_segments = num_of_segments;
	pthread_mutex_lock(&map_mutex);
	for (iter = 0; iter < num_of_segments; iter++) {
		assert(segments[iter]);
		(void)unmap_locked(segments[iter]);
	}
	pthread_mutex_unlock(&map_mutex);

	for (iter = 0; iter < num_of_segments; iter++) {
		free_args.phys_addr[iter] = segments[iter]->phys_addr;
		free(segments[iter]);
	}

	ioctl(fd, SIMAAI_IOC_MEM_FREE, &free_args);
	free(segments);
}

void *simaai_memory_map(simaai_memory_t *memory)
{
	void *base;
	void *vaddr;

	assert(memory);
	pthread_mutex_lock(&map_mutex);

	if (memory->vaddr) {
		if (memory->map_count == UINT_MAX) {
			errno = EOVERFLOW;
			pthread_mutex_unlock(&map_mutex);
			return NULL;
		}

		/* Reuse the existing VMA and retain it for this map call. */
		memory->map_count++;
		vaddr = memory->vaddr;
		pthread_mutex_unlock(&map_mutex);
		return vaddr;
	}

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		pthread_mutex_unlock(&map_mutex);
		return NULL;
	}

	/* Map the offset prefix but return the segment address. */
	base = mmap(NULL, memory->size + memory->offset, PROT_READ | PROT_WRITE,
		    MAP_SHARED, fd, memory->phys_addr - memory->offset);
	if (base == MAP_FAILED) {
		pthread_mutex_unlock(&map_mutex);
		return NULL;
	}

	memory->vaddr = (uint8_t *)base + memory->offset;
	memory->map_count = 1;
	vaddr = memory->vaddr;
	pthread_mutex_unlock(&map_mutex);
	return vaddr;
}

void simaai_memory_unmap(simaai_memory_t *memory)
{
	assert(memory);
	pthread_mutex_lock(&map_mutex);

	if (memory->map_count == 0) {
		pthread_mutex_unlock(&map_mutex);
		return;
	}

	if (memory->map_count > 1)
		memory->map_count--;
	else
		unmap_locked(memory);

	pthread_mutex_unlock(&map_mutex);
}

void *simaai_memory_get_virt(simaai_memory_t *memory)
{
	assert(memory);

	if (memory->vaddr)
		return memory->vaddr;
	else
		return NULL;
}

uint64_t simaai_memory_get_phys(simaai_memory_t *memory)
{
	assert(memory);

	return memory->phys_addr;
}

uint64_t simaai_memory_get_bus(simaai_memory_t *memory)
{
	assert(memory);

	return memory->bus_addr;
}

size_t simaai_memory_get_size(simaai_memory_t *memory)
{
	assert(memory);

	return memory->size;
}

uint32_t simaai_memory_get_target(simaai_memory_t *memory)
{
	assert(memory);

	return memory->target;
}

static void simaai_memory_exec_op_cvac(uintptr_t first, uintptr_t last)
{
	uintptr_t address;

	for (address = first; ; address += SIMAAI_CACHE_LINE_SIZE) {
		__asm__ __volatile__("dc cvac, %0\n\t" : : "r" (address) :"memory");
		if (address == last)
			break;
	}
	__asm__ __volatile__("dsb st\n\t" : : :"memory");
}

static void simaai_memory_exec_op_civac(uintptr_t first, uintptr_t last)
{
	uintptr_t address;

	for (address = first; ; address += SIMAAI_CACHE_LINE_SIZE) {
		__asm__ __volatile__("dc civac, %0\n\t" : : "r" (address) :"memory");
		if (address == last)
			break;
	}
	__asm__ __volatile__("dsb sy\n\t" : : :"memory");
}

static void simaai_memory_op_cache(simaai_memory_t *memory,
		unsigned int offset, unsigned int size, const char op)
{
	struct simaai_cache_range range;

	assert(memory);
	if (!memory->vaddr)
		return;

	if (!simaai_cache_range_init(&range, (uintptr_t)memory->vaddr,
			memory->size, offset, size))
		return;

	if (op == 'c')
		simaai_memory_exec_op_cvac(range.first_line, range.last_line);
	else if (op == 'i')
		simaai_memory_exec_op_civac(range.first_line, range.last_line);
}

void simaai_memory_flush_cache(simaai_memory_t *memory)
{
	simaai_memory_op_cache(memory, 0, 0, 'c');
}

void simaai_memory_flush_cache_part(simaai_memory_t *memory,
		unsigned int offset, unsigned int size)
{
	simaai_memory_op_cache(memory, offset, size, 'c');
}

void simaai_memory_invalidate_cache(simaai_memory_t *memory)
{
	simaai_memory_op_cache(memory, 0, 0, 'i');
}

void simaai_memory_invalidate_cache_part(simaai_memory_t *memory,
		unsigned int offset, unsigned int size)
{
	simaai_memory_op_cache(memory, offset, size, 'i');
}

simaai_memory_t*  simaai_memcpy(simaai_memory_t *dst, simaai_memory_t *src)
{
	struct simaai_memcpy_args memcpy_args = {0};
	int ret;

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		return NULL;
	}

	memcpy_args.src_addr = src->phys_addr;
	memcpy_args.dst_addr = dst->phys_addr;
	memcpy_args.size = (src->size > dst->size) ? (dst->size): (src->size);

	ret = ioctl(fd, SIMAAI_IOC_MEMCPY, &memcpy_args);
	if (ret < 0) {
		return NULL;
	}

	return dst;
}

simaai_memory_t*  simaai_memcpy_part(simaai_memory_t *dst, uint64_t dst_offset, simaai_memory_t *src, uint64_t src_offset, uint64_t size)
{
	struct simaai_memcpy_args memcpy_args = {0};
	int ret;

	if ( ((dst_offset + size) > (dst->size))|| ((src_offset + size) > (src->size))) 
		return NULL;

	if(fd < 0)
		fd = open(SIMAAI_ALLOCATOR, O_RDWR | O_SYNC);

	if (fd < 0) {
		return NULL;
	}

	memcpy_args.src_addr = src->phys_addr + src_offset;
	memcpy_args.dst_addr = dst->phys_addr + dst_offset;
	memcpy_args.size = size;
	ret = ioctl(fd, SIMAAI_IOC_MEMCPY, &memcpy_args);
	if (ret < 0) {
		return NULL;
	}

	return dst;
}
