# SPDX-License-Identifier: (GPL-2.0+ OR MIT)
#
# Copyright (c) 2021 Sima ai
#

CC       = $(CROSS_COMPILE)gcc
STRIP    = $(CROSS_COMPILE)strip
DEPFLAGS = -MD
CFLAGS   = -Wall -O2 -I .
override CFLAGS += -pthread
override LDFLAGS += -pthread

# Library
SONAME_MAJOR := 2
VERSION      := 2.1.3
LIBNAME   = simaaimem
LIBSONAME = $(addprefix lib, $(addsuffix .so, $(LIBNAME)))
LIBSRCS   = simaai_memory.c
LIBHDRS   = simaai_memory.h
LIBINTERNALHDRS = simaai_memory_cache.h
LIBOBJS  := $(addsuffix .o, $(basename $(LIBSRCS)))
LIBDEPS  := $(addsuffix .d, $(basename $(LIBSRCS)))
REAL_LIB := $(LIBSONAME).$(VERSION)
SONAME   := $(LIBSONAME).$(SONAME_MAJOR)

# Test application
APPNAME  = simaai_mem_test
APPSRCS  = main.c
APPOBJS := $(addsuffix .o, $(basename $(APPSRCS)))
APPDEPS := $(addsuffix .d, $(basename $(APPSRCS)))
MAP_TEST_NAME  = simaai_memory_map_lifecycle_test
# Fault-injection coverage for segment-allocation failure paths.
SEGMENT_TEST_NAME  = simaai_memory_segment_allocation_cleanup_test
SEGMENT_TEST_SRCS  = segment_allocation_cleanup_test.c
SEGMENT_TEST_OBJS := $(addsuffix .o, $(basename $(SEGMENT_TEST_SRCS)))
SEGMENT_TEST_DEPS := $(addsuffix .d, $(basename $(SEGMENT_TEST_SRCS)))
# API-contract coverage for DMA-BUF export arguments and error handling.
DMABUF_TEST_NAME  = simaai_memory_dmabuf_export_test
DMABUF_TEST_SRCS  = dmabuf_export_test.c
DMABUF_TEST_OBJS := $(addsuffix .o, $(basename $(DMABUF_TEST_SRCS)))
DMABUF_TEST_DEPS := $(addsuffix .d, $(basename $(DMABUF_TEST_SRCS)))
DMABUF_UAPI_TEST_SRC = dmabuf_uapi_contract_test.c
# Pure range-arithmetic coverage for cache-maintenance bounds and alignment.
CACHE_TEST_NAME = simaai_memory_cache_range_test
CACHE_TEST_SRC = cache_range_test.c

PREFIX ?= /usr
LIBDIR ?= $(PREFIX)/lib
INCDIR ?= $(PREFIX)/include/simaai
BINDIR ?= $(PREFIX)/bin

#Package details
PKGNAME ?= simaai-memory-lib
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig
PKGCFGFILE ?= $(PKGNAME).pc
CMAKEDIR ?= $(LIBDIR)/cmake/$(PKGNAME)

.PHONY: all check cache-range-test dmabuf-test dmabuf-uapi-test strip install \
	clean distclean map-lifecycle-test
all: $(REAL_LIB) $(APPNAME) $(PKGCFGFILE)

$(REAL_LIB) : $(LIBOBJS)
	$(CC) $(CFLAGS) -shared -fPIC -Wl,-soname,$(SONAME) $^ -o $@ $(LDFLAGS)
	ln -sf $@ $(LIBSONAME)

$(LIBOBJS) : Makefile $(LIBHDRS) $(LIBINTERNALHDRS)

%.o : %.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(CPPFLAGS) -c -fPIC $< -o $@

$(APPNAME) : $(APPOBJS)
	$(CC) $(CFLAGS) $^ -o $@ -L. -l$(LIBNAME) $(LDFLAGS)

$(APPOBJS) : $(REAL_LIB)

map-lifecycle-test: $(REAL_LIB) map_lifecycle_test.c
	$(CC) $(CFLAGS) map_lifecycle_test.c -o $(MAP_TEST_NAME) -L. -l$(LIBNAME) $(LDFLAGS)

$(SEGMENT_TEST_NAME) : $(SEGMENT_TEST_OBJS) $(LIBOBJS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS) \
		-Wl,--wrap=calloc -Wl,--wrap=free -Wl,--wrap=open -Wl,--wrap=ioctl

$(DMABUF_TEST_NAME) : $(DMABUF_TEST_OBJS) $(LIBOBJS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS) \
		-Wl,--wrap=open -Wl,--wrap=ioctl

dmabuf-test: $(DMABUF_TEST_NAME)

# Compile against the selected target headers so a missing or incompatible
# kernel DMA-BUF export UAPI is reported before packaging the library.
dmabuf-uapi-test: $(DMABUF_UAPI_TEST_SRC)
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only $<

$(CACHE_TEST_NAME): $(CACHE_TEST_SRC) $(LIBINTERNALHDRS)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(CACHE_TEST_SRC) -o $@ $(LDFLAGS)

cache-range-test: $(CACHE_TEST_NAME)

check: $(SEGMENT_TEST_NAME) $(CACHE_TEST_NAME)
	./$(SEGMENT_TEST_NAME) first-context
	./$(SEGMENT_TEST_NAME) later-context
	./$(SEGMENT_TEST_NAME) open-failure
	./$(SEGMENT_TEST_NAME) ioctl-failure
	./$(SEGMENT_TEST_NAME) success
	./$(CACHE_TEST_NAME)

strip : $(APPNAME) $(REAL_LIB)
	$(STRIP) $^

$(PKGCFGFILE): $(PKGCFGFILE).in
	sed -e "s|@VERSION@|$(VERSION)|g" $< > $@

install: $(REAL_LIB)
	install -d $(DESTDIR)$(LIBDIR)
	install -m 0755 $(REAL_LIB) $(DESTDIR)$(LIBDIR)
	ln -sf $(REAL_LIB) $(DESTDIR)$(LIBDIR)/$(SONAME)
	ln -sf $(SONAME)  $(DESTDIR)$(LIBDIR)/$(LIBSONAME)

	install -d $(DESTDIR)$(BINDIR)
	install -m 0755 $(APPNAME) $(DESTDIR)$(BINDIR)
	install -d $(DESTDIR)$(INCDIR)
	install -m 0755 $(LIBHDRS) $(DESTDIR)$(INCDIR)

	install -d $(DESTDIR)$(PKGCONFIGDIR)
	install -m 0644 $(PKGCFGFILE) $(DESTDIR)$(PKGCONFIGDIR)/$(PKGCFGFILE)
	install -d $(DESTDIR)$(CMAKEDIR)
	install -m 0644 cmake/$(PKGNAME)Targets.cmake $(DESTDIR)$(CMAKEDIR)
	install -m 0644 cmake/$(PKGNAME)Config.cmake $(DESTDIR)$(CMAKEDIR)

distclean : clean

clean :
	rm -f $(LIBOBJS) $(LIBDEPS) $(LIBSONAME).* $(APPOBJS) $(APPDEPS) $(APPNAME) \
		$(MAP_TEST_NAME) $(SEGMENT_TEST_OBJS) $(SEGMENT_TEST_DEPS) $(SEGMENT_TEST_NAME) \
		$(DMABUF_TEST_OBJS) $(DMABUF_TEST_DEPS) $(DMABUF_TEST_NAME) $(CACHE_TEST_NAME)

ifneq (,$(wildcard $(LIBDEPS)))
-include $(LIBDEPS)
endif

ifneq (,$(wildcard $(APPDEPS)))
-include $(APPDEPS)
endif

ifneq (,$(wildcard $(SEGMENT_TEST_DEPS)))
-include $(SEGMENT_TEST_DEPS)
endif

ifneq (,$(wildcard $(DMABUF_TEST_DEPS)))
-include $(DMABUF_TEST_DEPS)
endif
