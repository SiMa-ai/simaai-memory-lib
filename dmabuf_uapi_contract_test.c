// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
/* Compile-time guard for the canonical SiMaAI DMA-BUF export UAPI. */

#include <stddef.h>
#include <linux/simaai/simaai_memory_ioctl.h>

#ifndef SIMAAI_IOC_MEM_EXPORT_DMABUF
#error "SIMAAI_IOC_MEM_EXPORT_DMABUF is missing; stage linux-libc-dev from kernel PR 250"
#endif

_Static_assert(sizeof(struct simaai_export_dmabuf_args) == 32,
	       "unexpected SiMaAI DMA-BUF export payload size");
_Static_assert(offsetof(struct simaai_export_dmabuf_args, phys_addr) == 0,
	       "unexpected phys_addr offset");
_Static_assert(offsetof(struct simaai_export_dmabuf_args, flags) == 8,
	       "unexpected flags offset");
_Static_assert(offsetof(struct simaai_export_dmabuf_args, fd) == 12,
	       "unexpected fd offset");
_Static_assert(offsetof(struct simaai_export_dmabuf_args, size) == 16,
	       "unexpected size offset");
_Static_assert(offsetof(struct simaai_export_dmabuf_args, bus_addr) == 24,
	       "unexpected bus_addr offset");
_Static_assert(_IOC_TYPE(SIMAAI_IOC_MEM_EXPORT_DMABUF) == 'S',
	       "unexpected SiMaAI ioctl type");
_Static_assert(_IOC_NR(SIMAAI_IOC_MEM_EXPORT_DMABUF) == 4,
	       "unexpected SiMaAI export ioctl number");
_Static_assert(_IOC_SIZE(SIMAAI_IOC_MEM_EXPORT_DMABUF) ==
	       sizeof(struct simaai_export_dmabuf_args),
	       "ioctl payload and structure size disagree");
