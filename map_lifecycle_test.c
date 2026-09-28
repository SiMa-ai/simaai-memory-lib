// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/*
 * Copyright (c) 2026 Sima ai
 */

#include "simaai_memory.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define MAP_THREAD_COUNT 16
#define SEGMENT_COUNT 2

struct map_request {
	atomic_int *start;
	simaai_memory_t *memory;
};

static void *map_memory(void *argument)
{
	struct map_request *request = argument;

	while (!atomic_load_explicit(request->start, memory_order_acquire))
		sched_yield();

	return simaai_memory_map(request->memory);
}

static int simaai_vma_count(void)
{
	FILE *maps;
	char line[512];
	int count = 0;

	maps = fopen("/proc/self/maps", "r");
	if (!maps)
		return -1;

	while (fgets(line, sizeof(line), maps)) {
		if (strstr(line, "/dev/simaai-mem"))
			count++;
	}

	fclose(maps);
	return count;
}

static int run_concurrent_maps(simaai_memory_t *memory, int vmas_before)
{
	struct map_request requests[MAP_THREAD_COUNT] = {0};
	void *addresses[MAP_THREAD_COUNT] = {0};
	atomic_int start = 0;
	pthread_t threads[MAP_THREAD_COUNT];
	unsigned int created = 0;
	unsigned int index;
	int failed = 0;
	int result;
	int vmas_after;

	for (index = 0; index < MAP_THREAD_COUNT; index++) {
		requests[index].start = &start;
		requests[index].memory = memory;
		result = pthread_create(&threads[index], NULL, map_memory,
					&requests[index]);
		if (result != 0) {
			fprintf(stderr, "pthread_create failed: %s\n", strerror(result));
			failed = 1;
			break;
		}
		created++;
	}

	atomic_store_explicit(&start, 1, memory_order_release);
	for (index = 0; index < created; index++) {
		result = pthread_join(threads[index], &addresses[index]);
		if (result != 0) {
			fprintf(stderr, "pthread_join failed: %s\n", strerror(result));
			failed = 1;
		}
	}
	if (created != MAP_THREAD_COUNT)
		failed = 1;

	if (!addresses[0]) {
		fprintf(stderr, "concurrent mapping failed\n");
		failed = 1;
	}
	for (index = 1; index < created; index++) {
		if (addresses[index] != addresses[0]) {
			fprintf(stderr, "concurrent maps returned different addresses\n");
			failed = 1;
			break;
		}
	}
	vmas_after = simaai_vma_count();
	if (vmas_after < 0) {
		perror("/proc/self/maps");
		failed = 1;
	} else if (vmas_after != vmas_before + 1) {
		fprintf(stderr, "concurrent maps created more than one SiMaAI VMA\n");
		failed = 1;
	}

	for (index = 0; index < created; index++) {
		if (addresses[index])
			simaai_memory_unmap(memory);
	}

	if (simaai_memory_get_virt(memory) != NULL) {
		fprintf(stderr, "final concurrent unmap retained the mapping\n");
		failed = 1;
	}
	vmas_after = simaai_vma_count();
	if (vmas_after < 0) {
		perror("/proc/self/maps");
		failed = 1;
	} else if (vmas_after != vmas_before) {
		fprintf(stderr, "concurrent unmaps did not release the SiMaAI VMA\n");
		failed = 1;
	}

	return failed;
}

static int run_segment_free(int vmas_before)
{
	uint32_t sizes[SEGMENT_COUNT] = {4096, 4096};
	simaai_memory_t **segments;
	unsigned int index;
	int failed = 0;
	int vmas_after;

	segments = simaai_memory_alloc_segments(sizes, SEGMENT_COUNT,
					       SIMAAI_MEM_TARGET_GENERIC);
	if (!segments) {
		perror("simaai_memory_alloc_segments");
		return 1;
	}

	for (index = 0; index < SEGMENT_COUNT; index++) {
		if (!simaai_memory_map(segments[index])) {
			fprintf(stderr, "segment %u mapping failed\n", index);
			failed = 1;
			break;
		}
	}

	vmas_after = simaai_vma_count();
	if (vmas_after < 0) {
		perror("/proc/self/maps");
		failed = 1;
	} else if (!failed && vmas_after != vmas_before + SEGMENT_COUNT) {
		fprintf(stderr, "segment maps created an unexpected VMA count\n");
		failed = 1;
	}

	simaai_memory_free_segments(segments, SEGMENT_COUNT);
	vmas_after = simaai_vma_count();
	if (vmas_after < 0) {
		perror("/proc/self/maps");
		failed = 1;
	} else if (vmas_after != vmas_before) {
		fprintf(stderr, "free_segments retained a SiMaAI VMA\n");
		failed = 1;
	}

	return failed;
}

static int run_attach_detach(simaai_memory_t *owner, int vmas_before)
{
	simaai_memory_t *attached;
	unsigned char *address;
	int failed = 0;
	int vmas_after;

	attached = simaai_memory_attach(simaai_memory_get_phys(owner));
	if (!attached) {
		perror("simaai_memory_attach");
		return 1;
	}

	address = simaai_memory_map(attached);
	if (!address) {
		perror("mapping attached memory");
		simaai_memory_detach(attached);
		return 1;
	}
	address[0] = 0x5a;

	vmas_after = simaai_vma_count();
	if (vmas_after != vmas_before + 1) {
		fprintf(stderr, "attached context created an unexpected VMA count\n");
		failed = 1;
	}

	simaai_memory_detach(attached);
	if (simaai_vma_count() != vmas_before) {
		fprintf(stderr, "detach retained the attached VMA\n");
		failed = 1;
	}

	address = simaai_memory_map(owner);
	if (!address) {
		perror("mapping owner after detach");
		return 1;
	}
	if (address[0] != 0x5a) {
		fprintf(stderr, "detach changed the owner's physical allocation\n");
		failed = 1;
	}
	simaai_memory_unmap(owner);

	return failed;
}

int main(void)
{
	simaai_memory_t *memory;
	unsigned char *first;
	unsigned char *second;
	int vmas_before;
	int status = 1;

	vmas_before = simaai_vma_count();
	if (vmas_before < 0) {
		perror("/proc/self/maps");
		return 1;
	}

	memory = simaai_memory_alloc(4096, SIMAAI_MEM_TARGET_GENERIC);
	if (!memory) {
		perror("simaai_memory_alloc");
		return 1;
	}

	first = simaai_memory_map(memory);
	second = simaai_memory_map(memory);
	if (!first || !second) {
		fprintf(stderr, "mapping failed\n");
		goto out;
	}

	if (first != second) {
		fprintf(stderr, "repeated maps returned different addresses\n");
		goto out;
	}
	if (simaai_vma_count() != vmas_before + 1) {
		fprintf(stderr, "repeated maps created more than one SiMaAI VMA\n");
		goto out;
	}

	simaai_memory_unmap(memory);
	if (simaai_memory_get_virt(memory) != first) {
		fprintf(stderr, "first unmap invalidated a retained mapping\n");
		goto out;
	}
	first[0] = 0x5a;

	simaai_memory_unmap(memory);
	if (simaai_memory_get_virt(memory) != NULL) {
		fprintf(stderr, "final unmap retained the mapping\n");
		goto out;
	}
	if (simaai_vma_count() != vmas_before) {
		fprintf(stderr, "final unmap did not release the SiMaAI VMA\n");
		goto out;
	}

	simaai_memory_unmap(memory);
	if (simaai_vma_count() != vmas_before) {
		fprintf(stderr, "extra unmap changed the VMA count\n");
		goto out;
	}

	if (run_concurrent_maps(memory, vmas_before) != 0)
		goto out;
	if (run_attach_detach(memory, vmas_before) != 0)
		goto out;

	first = simaai_memory_map(memory);
	if (!first) {
		fprintf(stderr, "remapping failed\n");
		goto out;
	}

	simaai_memory_free(memory);
	memory = NULL;
	if (simaai_vma_count() != vmas_before) {
		fprintf(stderr, "free did not release the process mapping\n");
		goto out;
	}
	if (run_segment_free(vmas_before) != 0)
		goto out;

	status = 0;

out:
	if (memory)
		simaai_memory_free(memory);
	return status;
}
