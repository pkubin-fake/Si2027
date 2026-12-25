#ifndef GOWIN_PCIE_BAR_DRV_UAPI_H
#define GOWIN_PCIE_BAR_DRV_UAPI_H

#include <stdint.h>

#define RDMA_CH_NUM 1
#define WDMA_CH_NUM 1

#define GOWIN_SWITCH_BAR_OR_MEM _IOW ('G', 0x5, unsigned long)
#define GOWIN_REQUEST_DMA_MEM   _IOWR('G', 0x6, unsigned long)
#define GOWIN_RELEASE_DMA_MEM   _IOW ('G', 0x7, unsigned long)
#define GOWIN_GET_IRQ_COUNT     _IOWR('G', 0x9, unsigned long)

struct gowin_iotcl_param {
    union {
        uint32_t argv[8];
        struct {
            int32_t  dma_idx;
            uint32_t dma_size;
            uint32_t dma_realloc;
            uint32_t nu_2;
            void    *dma_addr;
            uint64_t dma_handle;
        };
        struct {
            int32_t  index;
            uint32_t dma_select;
        };
        struct {
            int32_t  irq_idx;
            uint32_t timeout_ms;
            int64_t  irq_prev_count;
        };
        struct {
            int64_t irq_count;
        };
    };
};

#endif
