CC ?= gcc
CFLAGS ?= -O2 -g -std=c11 -Wall -Wextra -Wpedantic -Werror

.PHONY: all clean
all: dma_concurrent_stress

dma_concurrent_stress: dma_concurrent_test.c gowin_pcie_bar_drv_uapi.h
	$(CC) $(CFLAGS) -o $@ dma_concurrent_test.c

clean:
	$(RM) dma_concurrent_stress
