//SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2021 Sima ai
 */

#ifndef _SIMAAI_MEMORY_H_
#define _SIMAAI_MEMORY_H_

#ifdef __cplusplus
extern "C"
{
#endif

#include <stddef.h>
#include <stdint.h>

/*
 * Memory chunk context.
 */
typedef struct simaai_memory_t simaai_memory_t;

/*
 * Memory type to allocate.
 * The memory type depends on the target processor because
 * some targets operate only in 32 bit address space,
 * others could use arbitrary allocated memory regions.
 */
#define SIMAAI_MEM_TARGET_GENERIC	(0)
#define SIMAAI_MEM_TARGET_OCM		(1)
#define SIMAAI_MEM_TARGET_DMS0		(2)
#define SIMAAI_MEM_TARGET_DMS1		(3)
#define SIMAAI_MEM_TARGET_DMS2		(4)
#define SIMAAI_MEM_TARGET_DMS3		(5)
#define SIMAAI_MEM_TARGET_EV74		(SIMAAI_MEM_TARGET_GENERIC) /* relocated to target generic */

#define SIMAAI_MEM_TARGET_ALL		(SIMAAI_MEM_TARGET_EV74)

#define SIMAAI_MEM_TARGET_UNKNOWN	SIMAAI_MEM_TARGET_ALL

#define SIMAAI_MEM_FLAG_CACHED	(1 << 0)
#define SIMAAI_MEM_FLAG_RDONLY	(1 << 1)
#define SIMAAI_MEM_FLAG_DEFAULT	(0x0)

/**
 * @brief Allocate contiguous memory chunk of given size with default flags:
 *        non-cachable, writable
 *
 * @param size Memory chunk size.
 * @param target Target memory type to allocate.
 * @return Allocated memory chunk context that can later be successfully
 *         passed to simaai_memory_* functions or NULL in case of failure.
 */
simaai_memory_t *simaai_memory_alloc(unsigned int size, int target);

/**
 * @brief Allocate contiguous memory chunk of given size with specific flags.
 *
 * @param size Memory chunk size.
 * @param target Target memory type to allocate.
 * @param flags Memory flags (cacheable, writable, etc).
 * @return Allocated memory chunk context that can later be successfully
 *         passed to simaai_memory_* functions or NULL in case of failure.
 */
simaai_memory_t *simaai_memory_alloc_flags(unsigned int size, int target, int flags);


/**
 * @brief Allocate contiguous memory chunk of given sizes with default flags:
 *        non-cachable, writable
 *
 * @param segments array of different segment size to be allocated
 * @param num_of_segments size of the segment_size array
 * @param target Target memory type to allocate.
 * @return array of simaai_memory_t pointer, with size of the array equal to num_of_segments
               or NULL in case of failure. each pointer represents the segment allocated from segment_size
               array.
 */
simaai_memory_t **simaai_memory_alloc_segments(uint32_t *segments,
       uint32_t num_of_segments, int target);

/**
 * @brief Allocate contiguous memory chunk of given sizes with specific flags
 *
 * @param segment_size array of different segment size to be allocated
 * @param num_of_segments size of the segment_size array
 * @param target Target memory type to allocate.
 * @param flags Memory flags (cacheable, writable, etc).
 * @return array of simaai_memory_t pointer, with size of the array equal to num_of_segments
               or NULL in case of failure. each pointer represents the segment allocated from segment_size
               array.
 */
simaai_memory_t **simaai_memory_alloc_segments_flags(uint32_t *segments,
       uint32_t num_of_segments, int target, int flags);

/**
 * @brief Attach to the previously allocated memory chunk by physical address.
 *
 * @param phys_addr Physical address of buffer to attach.
 * @return Allocated memory chunk context that can later be successfully
 *         passed to simaai_memory_* functions and destroyed with
 *         simaai_memory_detach(), or NULL in case of failure.
 */
simaai_memory_t *simaai_memory_attach(uint64_t phys_addr);

/**
 * @brief Export a SiMaAI memory allocation as a DMA-BUF file descriptor.
 *
 * The caller owns the returned descriptor and must close it. Exporting does
 * not transfer ownership of the memory context or its physical allocation;
 * the context must remain valid while this function executes and must still be
 * released with simaai_memory_free(), simaai_memory_free_segments(), or
 * simaai_memory_detach(), as appropriate.
 *
 * @param memory The memory allocation or segment to export.
 * @param flags Descriptor flags: 0 or O_CLOEXEC.
 * @return A non-negative DMA-BUF file descriptor, or -1 with errno set.
 */
int simaai_memory_export_dmabuf_fd(simaai_memory_t *memory, uint32_t flags);

/**
 * @brief Destroy an attached memory context.
 *
 * Releases the retained VMA and local context without releasing the physical
 * allocation owned by the original allocator. Concurrent use of the context
 * is invalid.
 *
 * @param memory Context returned by simaai_memory_attach().
 * @return None.
 */
void simaai_memory_detach(simaai_memory_t *memory);

/**
 * @brief Free the previously allocated memory chunk.
 *
 * Releases the retained VMA and physical allocation. Concurrent use of the
 * context is invalid. A VMA cleanup failure does not preserve the context or
 * physical allocation.
 *
 * @param memory The context of the memory chunk to be freed.
 * @return None.
 */
void simaai_memory_free(simaai_memory_t *memory);

/**
 * @brief Free the previously allocated memory segments.
 *
 * Releases each retained VMA and physical allocation. Concurrent use of any
 * context is invalid. A VMA cleanup failure does not preserve the contexts or
 * physical allocations.
 *
 * @param segments array of segments to be freed
 * @param num_of_segments size of the segment array
 * @return None.
 */
void simaai_memory_free_segments(simaai_memory_t **segments, unsigned int num_of_segments);

/**
 * @brief Map the previously allocated memory chunk.
 *
 * Repeated or concurrent calls reuse one VMA per context. Every successful
 * call must be matched by simaai_memory_unmap(). Reference-count overflow
 * returns NULL and sets errno to EOVERFLOW.
 *
 * @param memory The memory chunk context.
 * @return A starting virtual address of memory chunk,
 *         or NULL in case of failure.
 */
void *simaai_memory_map(simaai_memory_t *memory);

/**
 * @brief Release one reference to the mapped memory chunk.
 *
 * The final matching call releases the VMA. Calls made after the mapping has
 * already been released have no effect.
 *
 * @param memory The memory chunk context.
 * @return None.
 */
void simaai_memory_unmap(simaai_memory_t *memory);

/**
 * @brief Get the virtual address of the previously allocated
 *        and mapped memory chunk.
 *
 * Returns a non-owning address and does not retain the mapping. The address is
 * valid only while at least one successful map call remains unmatched.
 *
 * @param memory The memory chunk context.
 * @return A memory chunk starting virtual address.
 */
void *simaai_memory_get_virt(simaai_memory_t *memory);

/**
 * @brief Get the physical address of the previously allocated memory chunk.
 *
 * @param memory The memory chunk context.
 * @return A memory chunk starting physical address.
 */
uint64_t simaai_memory_get_phys(simaai_memory_t *memory);

/**
 * @brief Get the bus address of the previously allocated memory chunk.
 *
 * @param memory The memory chunk context.
 * @return A memory chunk starting bus address.
 */
uint64_t simaai_memory_get_bus(simaai_memory_t *memory);

/**
 * @brief Get the size of the allocated memory chunk.
 *
 * @param memory The memory chunk context.
 * @return Memory chunk size.
 */
size_t simaai_memory_get_size(simaai_memory_t *memory);

/**
 * @brief Get target hardware of the allocated memory chunk.
 *
 * @param memory The memory chunk context.
 * @return Memory chunk target hardware.
 */
uint32_t simaai_memory_get_target(simaai_memory_t *memory);

/**
 * @brief Flush cache of the allocated memory chunk.
 *        Should be called after the last write from the application cores.
 *
 * @param memory The memory chunk context.
 * @return None.
 */
void simaai_memory_flush_cache(simaai_memory_t *memory);

/**
 * @brief Flush cache of the allocated memory chunk.
 *        Should be called after the last write from the application cores.
 *
 * @param memory The memory chunk context.
 * @param size Memory chunk offset inside the buffer to flush.
 * @param size Memory chunk size to flush.
 * @return None.
 */
void simaai_memory_flush_cache_part(simaai_memory_t *memory, unsigned int offset, unsigned int size);

/**
 * @brief Invalidate cache of the allocated memory chunk.
 *        Should be called before the first read from the application cores.
 *
 * @param memory The memory chunk context.
 * @return None.
 */
void simaai_memory_invalidate_cache(simaai_memory_t *memory);

/**
 * @brief Invalidate cache of the allocated memory chunk.
 *        Should be called before the first read from the application cores.
 *
 * @param memory The memory chunk context.
 * @param size Memory chunk offset inside the buffer to invalidate.
 * @param size Memory chunk size to invalidate.
 * @return None.
 */
void simaai_memory_invalidate_cache_part(simaai_memory_t *memory, unsigned int offset, unsigned int size);


/**
 * @brief copy  the memory chunk from source to destination:
 *
 * @param dst The context of the memory chunk to be copied.
 * @param src The context of the source memory chunk.
 * @return array of  destination simaai_memory_t pointer
               or NULL in case of failure.
 */
simaai_memory_t *simaai_memcpy(simaai_memory_t *dst, simaai_memory_t *src);
/**
 * @brief copy  the memory chunk from source to destination:
 *
 * @param dst The context of the memory chunk to be copied.
 * @param dst_offset Memory chunk offset inside the destination buffer.
 * @param src The context of the source memory chunk.
 * @param src_offset Memory chunk offset inside the source buffer.
 * @param size Memory chunk size to be copied.
 * @return array of  destination simaai_memory_t pointer
               or NULL in case of failure.
 */
simaai_memory_t*  simaai_memcpy_part(simaai_memory_t *dst, uint64_t dst_offset, simaai_memory_t *src, uint64_t src_offset, uint64_t size);

#ifdef __cplusplus
}
#endif /* extern "C" { */
#endif /* _SIMAAI_MEMORY_H_ */
