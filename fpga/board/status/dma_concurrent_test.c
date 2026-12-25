#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "gowin_pcie_bar_drv_uapi.h"
#include "game_snapshot_v1.h"

#define BAR_SIZE          4096u
#define DMA_BUFFER_SIZE   4096u
#define DMA_IDLE_MASK     0xc0000000u
#define DMA_IDLE_VALUE    0xc0000000u
#define TX_TAG            0x31u
#define RX_TAG            0x41u
#define POISON_WORD       0xccccccccu
#define TRACE_ARM_WORD    0x54524143u
#define TRACE_ARM_LENGTH_PREFIX 0xa57d0000u
#define TRACE_DUMP_WORD   0x44554d50u
#define TRACE_HEADER_MASK 0xff000000u
#define TRACE_HEADER_TAG  0xd7000000u
#define TRACE_DEPTH       32u
#define TRACE_DUMP_BYTES  2176u
#define TLP_CAPTURE_BYTES 4096u
#define TLP_DESC_MASK     0xff000000u
#define TLP_DESC_TAG      0xd8000000u

enum capture_mode {
    CAPTURE_RAW = 0,
    CAPTURE_TRANSFORM = 1,
    CAPTURE_GSP = 2
};

typedef struct {
    uint32_t frame_id;
    uint16_t section_count;
    uint16_t base_count;
    uint16_t transform_count;
    uint16_t enemy_count;
    uint32_t enemy_position_sum;
} GspExpected;

typedef struct {
    volatile uint32_t ctrl;
    volatile uint32_t chsw;
    volatile uint32_t intr;
    volatile uint32_t aclr;
    volatile uint32_t ista;
    volatile uint32_t rsv1[3];
    volatile uint32_t devctrl;
    volatile uint32_t rsv2[55];
    struct {
        volatile uint32_t rdma_src_lo;
        volatile uint32_t rdma_src_hi;
        volatile uint32_t rdma_len;
        volatile uint32_t rdma_tag;
        volatile uint32_t rdma_it_level;
        volatile uint32_t rdma_status;
        volatile uint32_t rdma_rsv[58];
        volatile uint32_t wdma_dst_lo;
        volatile uint32_t wdma_dst_hi;
        volatile uint32_t wdma_len;
        volatile uint32_t wdma_tag;
        volatile uint32_t wdma_it_level;
        volatile uint32_t wdma_status;
        volatile uint32_t wdma_rsv[58];
    } channel[8];
} GowinBar;

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int open_device(void)
{
    int fd = open("/dev/gowin_pcie_demo", O_RDWR | O_SYNC);
    if (fd < 0) {
        fd = open("/dev/gowin_pcie_bar_0", O_RDWR | O_SYNC);
    }
    return fd;
}

static int select_mapping(int fd, int map_bar, int index)
{
    struct gowin_iotcl_param p;
    memset(&p, 0, sizeof(p));
    p.dma_select = map_bar ? 0u : 1u;
    p.index = index;
    return ioctl(fd, GOWIN_SWITCH_BAR_OR_MEM, &p);
}

static void *map_bar0(int fd)
{
    if (select_mapping(fd, 1, 0) != 0) {
        return MAP_FAILED;
    }
    return mmap(NULL, BAR_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
}

static uint64_t request_dma_buffer(int fd, int index, size_t size)
{
    struct gowin_iotcl_param p;
    memset(&p, 0, sizeof(p));
    p.dma_idx = index;
    p.dma_size = (uint32_t)size;
    p.dma_realloc = 0;
    if (ioctl(fd, GOWIN_REQUEST_DMA_MEM, &p) != 0) {
        return 0;
    }
    return p.dma_handle;
}

static void *map_dma_buffer(int fd, int index, size_t size)
{
    if (select_mapping(fd, 0, index) != 0) {
        return MAP_FAILED;
    }
    return mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
}

static int release_dma_buffer(int fd, int index)
{
    struct gowin_iotcl_param p;
    memset(&p, 0, sizeof(p));
    p.dma_idx = index;
    return ioctl(fd, GOWIN_RELEASE_DMA_MEM, &p);
}

static int64_t irq_count(int fd, int index, int *supported)
{
    struct gowin_iotcl_param p;
    memset(&p, 0, sizeof(p));
    p.irq_idx = index;
    if (ioctl(fd, GOWIN_GET_IRQ_COUNT, &p) != 0) {
        *supported = 0;
        return -1;
    }
    *supported = 1;
    return p.irq_count;
}

static int dma_is_idle(uint32_t status)
{
    return status != 0xffffffffu &&
           (status & DMA_IDLE_MASK) == DMA_IDLE_VALUE;
}

static int wait_idle(volatile uint32_t *status, unsigned timeout_ms,
                     uint32_t *last)
{
    uint64_t deadline = monotonic_ms() + timeout_ms;
    for (;;) {
        __sync_synchronize();
        *last = *status;
        if (dma_is_idle(*last)) {
            return 0;
        }
        if (monotonic_ms() >= deadline) {
            return -1;
        }
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
}

static uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void fill_tx_pattern(uint32_t *words, size_t word_count)
{
    uint32_t state = 0x4f52414eu; /* "ORAN" seed */
    for (size_t i = 0; i < word_count; ++i) {
        words[i] = xorshift32(&state) ^ (uint32_t)i;
    }
    if (word_count > 0) words[0] = 0x54583131u; /* "TX11" */
    if (word_count > 1) words[1] = (uint32_t)(word_count * 4u);
    if (word_count > 2) words[2] = 0x20261104u;
    if (word_count > 3) words[3] = 0xa5a55a5au;
}

static uint32_t crc32_bytes(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

static int validate_gsp_frame(uint8_t *frame, size_t bytes,
                              GspExpected *expected)
{
    gsp_frame_header_v1 *header = (gsp_frame_header_v1 *)frame;
    gsp_section_desc_v1 *directory;
    gsp_local_player_v1 *local = NULL;
    gsp_entity_base_v1 *base = NULL;
    gsp_entity_transform_v1 *transform = NULL;
    uint32_t saved_frame_crc;
    uint8_t header_copy[sizeof(*header)];

    memset(expected, 0, sizeof(*expected));
    if (bytes < sizeof(*header) || bytes > GSP_PROFILE_P4096_BYTES ||
        (bytes % GSP_DMA_ALIGNMENT) != 0u ||
        header->magic != GSP_MAGIC ||
        header->version_major != GSP_VERSION_MAJOR ||
        header->header_bytes != sizeof(*header) ||
        header->descriptor_bytes != sizeof(gsp_section_desc_v1) ||
        header->total_bytes != bytes || header->section_count > 8u ||
        header->directory_offset + header->section_count *
            sizeof(gsp_section_desc_v1) > header->payload_offset)
        return 10;

    memcpy(header_copy, header, sizeof(header_copy));
    ((gsp_frame_header_v1 *)header_copy)->header_crc32 = 0;
    ((gsp_frame_header_v1 *)header_copy)->frame_crc32 = 0;
    if (crc32_bytes(header_copy, sizeof(header_copy)) != header->header_crc32)
        return 11;
    saved_frame_crc = header->frame_crc32;
    header->frame_crc32 = 0;
    if (crc32_bytes(frame, bytes) != saved_frame_crc) {
        header->frame_crc32 = saved_frame_crc;
        return 12;
    }
    header->frame_crc32 = saved_frame_crc;

    directory = (gsp_section_desc_v1 *)(frame + header->directory_offset);
    for (uint16_t i = 0; i < header->section_count; ++i) {
        gsp_section_desc_v1 *desc = &directory[i];
        if (desc->record_bytes == 0u ||
            desc->record_count * (uint32_t)desc->record_bytes != desc->bytes ||
            desc->offset < header->payload_offset ||
            desc->offset + desc->bytes > bytes ||
            (desc->flags & GSP_SECTION_F_CRC32 &&
             crc32_bytes(frame + desc->offset, desc->bytes) != desc->crc32))
            return 20 + i;
        if (desc->section_type == GSP_SEC_LOCAL_PLAYER &&
            desc->record_bytes >= sizeof(*local) && desc->record_count == 1u)
            local = (gsp_local_player_v1 *)(frame + desc->offset);
        else if (desc->section_type == GSP_SEC_ENTITY_BASE &&
                 desc->record_bytes >= sizeof(*base)) {
            base = (gsp_entity_base_v1 *)(frame + desc->offset);
            expected->base_count = (uint16_t)desc->record_count;
        } else if (desc->section_type == GSP_SEC_ENTITY_TRANSFORM &&
                   desc->record_bytes >= sizeof(*transform)) {
            transform = (gsp_entity_transform_v1 *)(frame + desc->offset);
            expected->transform_count = (uint16_t)desc->record_count;
        }
    }
    if (!local || !base || !transform ||
        expected->base_count != expected->transform_count ||
        expected->base_count > 32u)
        return 40;
    for (uint16_t i = 0; i < expected->base_count; ++i) {
        uint32_t required = GSP_ENTITY_F_ACTIVE | GSP_ENTITY_F_ALIVE;
        if (base[i].entity_id != transform[i].entity_id)
            return 41;
        if ((base[i].flags & required) == required &&
            base[i].team_id != local->team_id) {
            expected->enemy_count++;
            expected->enemy_position_sum +=
                (uint32_t)transform[i].position_q16_16[0] +
                (uint32_t)transform[i].position_q16_16[1] +
                (uint32_t)transform[i].position_q16_16[2];
        }
    }
    expected->frame_id = header->frame_id;
    expected->section_count = header->section_count;
    return 0;
}

static void print_status(int fd, const GowinBar *bar)
{
    int rdma_irq_ok = 0;
    int wdma_irq_ok = 0;
    int64_t rdma_irq = irq_count(fd, 0, &rdma_irq_ok);
    int64_t wdma_irq = irq_count(fd, RDMA_CH_NUM, &wdma_irq_ok);

    printf("ctrl=0x%08" PRIx32 " chsw=0x%08" PRIx32
           " intr=0x%08" PRIx32 " ista=0x%08" PRIx32 "\n",
           bar->ctrl, bar->chsw, bar->intr, bar->ista);
    printf("rdma_status=0x%08" PRIx32 " idle=%s\n",
           bar->channel[0].rdma_status,
           dma_is_idle(bar->channel[0].rdma_status) ? "yes" : "no");
    printf("wdma_status=0x%08" PRIx32 " idle=%s\n",
           bar->channel[0].wdma_status,
           dma_is_idle(bar->channel[0].wdma_status) ? "yes" : "no");
    if (rdma_irq_ok && wdma_irq_ok) {
        printf("irq_count: rdma=%" PRId64 " wdma=%" PRId64 "\n",
               rdma_irq, wdma_irq);
    } else {
        printf("irq_count: unavailable (polling status is still usable)\n");
    }
}

static int run_status(int fd, GowinBar *bar)
{
    print_status(fd, bar);
    puts("STATUS_ONLY_OK: no DMA command was submitted.");
    return 0;
}

static int run_tx_only(int fd, GowinBar *bar, size_t bytes)
{
    uint32_t *src = MAP_FAILED;
    uint64_t src_dma = 0;
    uint32_t last_status = 0;
    int released = 0;
    int ret = 1;

    if (bytes < 128u || bytes > DMA_BUFFER_SIZE || (bytes % 128u) != 0u) {
        fprintf(stderr, "bytes must be 128..4096 and a multiple of 128\n");
        return 2;
    }

    puts("[1/5] Checking that both DMA command queues are idle...");
    if (!dma_is_idle(bar->channel[0].rdma_status) ||
        !dma_is_idle(bar->channel[0].wdma_status)) {
        fprintf(stderr, "REFUSED: a DMA queue is not idle; do not submit another command.\n");
        print_status(fd, bar);
        return 3;
    }

    puts("[2/5] Allocating one coherent source buffer (index 0)...");
    src_dma = request_dma_buffer(fd, 0, DMA_BUFFER_SIZE);
    if (src_dma == 0) {
        perror("GOWIN_REQUEST_DMA_MEM");
        fprintf(stderr, "A buffer may remain from an earlier failed run. Do not force reallocate it.\n");
        return 4;
    }
    src = map_dma_buffer(fd, 0, DMA_BUFFER_SIZE);
    if (src == MAP_FAILED) {
        perror("mmap DMA buffer");
        goto cleanup_safe;
    }

    puts("[3/5] Filling deterministic TX11 data in CPU DDR...");
    fill_tx_pattern(src, bytes / sizeof(uint32_t));
    __sync_synchronize();
    printf("bytes=%zu dma_addr=0x%016" PRIx64
           " first=0x%08" PRIx32 " last=0x%08" PRIx32
           " crc32=0x%08" PRIx32 "\n",
           bytes, src_dma, src[0], src[bytes / 4u - 1u],
           crc32_bytes((const uint8_t *)src, bytes));

    puts("[4/5] Submitting H2C/RDMA only; both datapaths stay enabled, but no WDMA command is written...");
    bar->ctrl = 1u;
    /* Keep both datapaths enabled so the fixed loopback does not discard H2C
     * payload. Direction isolation is defined by which command/tag is
     * submitted, not by shutting down the opposite datapath. */
    bar->chsw = 0x00010001u;
    __sync_synchronize();
    bar->channel[0].rdma_src_lo = (uint32_t)(src_dma & 0xffffffffu);
    bar->channel[0].rdma_src_hi = (uint32_t)(src_dma >> 32);
    bar->channel[0].rdma_len = (uint32_t)(bytes / sizeof(uint32_t));
    __sync_synchronize();
    bar->channel[0].rdma_tag = TX_TAG; /* tag is the submit doorbell */
    (void)bar->channel[0].rdma_tag;
    __sync_synchronize();

    if (wait_idle(&bar->channel[0].rdma_status, 1000u, &last_status) != 0) {
        fprintf(stderr, "H2C_TIMEOUT: rdma_status=0x%08" PRIx32 "\n", last_status);
        fprintf(stderr, "STOP NOW. Do not release DMA memory, rerun, unload the driver, or start RX.\n");
        fprintf(stderr, "Power-cycle/recover the board before the next DMA experiment.\n");
        goto cleanup_uncertain;
    }

    puts("[5/5] H2C command completed; releasing the now-safe source buffer...");
    if (release_dma_buffer(fd, 0) != 0) {
        perror("GOWIN_RELEASE_DMA_MEM");
        goto cleanup_uncertain;
    }
    released = 1;
    printf("rdma_status=0x%08" PRIx32 " wdma_status=0x%08" PRIx32 "\n",
           bar->channel[0].rdma_status, bar->channel[0].wdma_status);
    puts("TX_COMMAND_PATH_PASS");
    puts("BOUNDARY: this proves CPU->FPGA H2C command completion only.");
    puts("Payload consumption still needs FPGA-side digest/ILA/observer evidence.");
    puts("Do not run an RX-only command yet: the current fixed bitstream may retain TX data in its loopback path.");
    ret = 0;
    goto cleanup_common;

cleanup_safe:
    if (!released && src_dma != 0) {
        if (release_dma_buffer(fd, 0) == 0) released = 1;
    }
    goto cleanup_common;

cleanup_uncertain:
    /* Intentionally retain the coherent buffer if DMA completion is uncertain. */
cleanup_common:
    if (src != MAP_FAILED) munmap(src, DMA_BUFFER_SIZE);
    return ret;
}

static int run_rx_drain(int fd, GowinBar *bar, size_t bytes)
{
    uint32_t *dst = MAP_FAILED;
    uint32_t *expected = NULL;
    uint64_t dst_dma = 0;
    uint32_t last_status = 0;
    size_t words = bytes / sizeof(uint32_t);
    size_t mismatch_count = 0;
    int released = 0;
    int ret = 1;

    if (bytes < 128u || bytes > DMA_BUFFER_SIZE || (bytes % 128u) != 0u) {
        fprintf(stderr, "bytes must be 128..4096 and a multiple of 128\n");
        return 2;
    }

    puts("[1/6] Checking that both DMA command queues are idle...");
    if (!dma_is_idle(bar->channel[0].rdma_status) ||
        !dma_is_idle(bar->channel[0].wdma_status)) {
        fprintf(stderr, "REFUSED: a DMA queue is not idle; do not submit another command.\n");
        print_status(fd, bar);
        return 3;
    }

    puts("[2/6] Allocating one coherent destination buffer (index 1)...");
    dst_dma = request_dma_buffer(fd, 1, DMA_BUFFER_SIZE);
    if (dst_dma == 0) {
        perror("GOWIN_REQUEST_DMA_MEM");
        fprintf(stderr, "A buffer may remain from an earlier failed run. Do not force reallocate it.\n");
        return 4;
    }
    dst = map_dma_buffer(fd, 1, DMA_BUFFER_SIZE);
    if (dst == MAP_FAILED) {
        perror("mmap DMA buffer");
        goto cleanup_safe;
    }

    expected = calloc(words, sizeof(*expected));
    if (!expected) {
        perror("calloc expected pattern");
        goto cleanup_safe;
    }
    fill_tx_pattern(expected, words);
    for (size_t i = 0; i < words; ++i) dst[i] = POISON_WORD;
    __sync_synchronize();

    puts("[3/6] Submitting C2H/WDMA only; both datapaths stay enabled, but no RDMA command is written...");
    bar->ctrl = 1u;
    bar->chsw = 0x00010001u;
    __sync_synchronize();
    bar->channel[0].wdma_dst_lo = (uint32_t)(dst_dma & 0xffffffffu);
    bar->channel[0].wdma_dst_hi = (uint32_t)(dst_dma >> 32);
    bar->channel[0].wdma_len = (uint32_t)words;
    __sync_synchronize();
    bar->channel[0].wdma_tag = RX_TAG; /* tag is the submit doorbell */
    (void)bar->channel[0].wdma_tag;
    __sync_synchronize();

    puts("[4/6] Waiting for the queued FPGA loopback payload to reach CPU DDR...");
    if (wait_idle(&bar->channel[0].wdma_status, 1000u, &last_status) != 0) {
        fprintf(stderr, "C2H_TIMEOUT: wdma_status=0x%08" PRIx32 "\n", last_status);
        fprintf(stderr, "STOP NOW. Do not release DMA memory, rerun, unload the driver, or submit DMA.\n");
        fprintf(stderr, "Power-cycle/recover the board before the next DMA experiment.\n");
        goto cleanup_uncertain;
    }
    __sync_synchronize();

    puts("[5/6] Restoring the loopback inversion and comparing every 32-bit word...");
    for (size_t i = 0; i < words; ++i) {
        uint32_t recovered = ~dst[i];
        if (recovered != expected[i]) {
            if (mismatch_count < 8u) {
                fprintf(stderr,
                        "mismatch[%zu]: raw_rx=0x%08" PRIx32
                        " recovered=0x%08" PRIx32
                        " expected=0x%08" PRIx32 "\n",
                        i, dst[i], recovered, expected[i]);
            }
            ++mismatch_count;
        }
        dst[i] = recovered;
    }

    printf("bytes=%zu dma_addr=0x%016" PRIx64
           " recovered_first=0x%08" PRIx32
           " recovered_last=0x%08" PRIx32
           " recovered_crc32=0x%08" PRIx32 " mismatches=%zu\n",
           bytes, dst_dma, dst[0], dst[words - 1u],
           crc32_bytes((const uint8_t *)dst, bytes), mismatch_count);

    puts("[6/6] WDMA completed; releasing the now-safe destination buffer...");
    if (release_dma_buffer(fd, 1) != 0) {
        perror("GOWIN_RELEASE_DMA_MEM");
        goto cleanup_uncertain;
    }
    released = 1;
    bar->chsw = 0x00010001u;
    __sync_synchronize();

    if (mismatch_count != 0u) {
        puts("RX_DRAIN_DATA_FAIL");
        ret = 5;
    } else {
        puts("RX_DRAIN_DATA_PASS");
        puts("The retained TX11 payload completed FPGA->CPU C2H and matched all words.");
        ret = 0;
    }
    goto cleanup_common;

cleanup_safe:
    if (!released && dst_dma != 0) {
        if (release_dma_buffer(fd, 1) == 0) released = 1;
    }
    goto cleanup_common;

cleanup_uncertain:
    /* Intentionally retain the coherent buffer if DMA completion is uncertain. */
cleanup_common:
    free(expected);
    if (dst != MAP_FAILED) munmap(dst, DMA_BUFFER_SIZE);
    return ret;
}

static void fill_pattern_a(uint32_t *words, size_t word_count)
{
    for (size_t i = 0; i < word_count; ++i)
        words[i] = 0xa1000000u | (uint32_t)i;
}

static int submit_pair(GowinBar *bar,
                       uint64_t src_dma, uint64_t dst_dma,
                       size_t words, uint32_t tx_tag, uint32_t rx_tag,
                       int wdma_first,
                       int *saw_rdma_busy_out,
                       int *saw_wdma_busy_out,
                       int *saw_both_busy_out)
{
    uint64_t deadline_ns;
    int saw_rdma_busy = 0;
    int saw_wdma_busy = 0;
    int saw_both_busy = 0;

    bar->channel[0].wdma_dst_lo = (uint32_t)(dst_dma & 0xffffffffu);
    bar->channel[0].wdma_dst_hi = (uint32_t)(dst_dma >> 32);
    bar->channel[0].wdma_len = (uint32_t)words;
    bar->channel[0].rdma_src_lo = (uint32_t)(src_dma & 0xffffffffu);
    bar->channel[0].rdma_src_hi = (uint32_t)(src_dma >> 32);
    bar->channel[0].rdma_len = (uint32_t)words;
    __sync_synchronize();

    if (wdma_first) {
        /* DUMP is not part of the measured overlap window.  Arm its receive
         * destination first so the leading b5000001 word cannot be lost. */
        bar->channel[0].wdma_tag = rx_tag;
        (void)bar->channel[0].wdma_tag;
        __sync_synchronize();
        bar->channel[0].rdma_tag = tx_tag;
        (void)bar->channel[0].rdma_tag;
        __sync_synchronize();
    } else {
        /* The measured transfer keeps the v49 RDMA-first order that produced
         * real FPGA-observed H2C/C2H overlap on hardware. */
        bar->channel[0].rdma_tag = tx_tag;
        (void)bar->channel[0].rdma_tag;
        __sync_synchronize();
        bar->channel[0].wdma_tag = rx_tag;
        (void)bar->channel[0].wdma_tag;
        __sync_synchronize();
    }

    deadline_ns = monotonic_ns() + 1000000000ull;
    for (;;) {
        uint32_t rdma_status = bar->channel[0].rdma_status;
        uint32_t wdma_status = bar->channel[0].wdma_status;
        int rdma_idle = dma_is_idle(rdma_status);
        int wdma_idle = dma_is_idle(wdma_status);

        if (!rdma_idle) saw_rdma_busy = 1;
        if (!wdma_idle) saw_wdma_busy = 1;
        if (!rdma_idle && !wdma_idle) saw_both_busy = 1;
        if (rdma_idle && wdma_idle) break;
        if (monotonic_ns() >= deadline_ns) {
            fprintf(stderr,
                    "TRACE_PAIR_TIMEOUT rdma=0x%08" PRIx32
                    " wdma=0x%08" PRIx32 "\n",
                    rdma_status, wdma_status);
            return -1;
        }
    }
    __sync_synchronize();
    if (saw_rdma_busy_out) *saw_rdma_busy_out = saw_rdma_busy;
    if (saw_wdma_busy_out) *saw_wdma_busy_out = saw_wdma_busy;
    if (saw_both_busy_out) *saw_both_busy_out = saw_both_busy;
    return 0;
}

static uint32_t byte_swap32(uint32_t value)
{
    return ((value & 0x000000ffu) << 24) |
           ((value & 0x0000ff00u) << 8)  |
           ((value & 0x00ff0000u) >> 8)  |
           ((value & 0xff000000u) >> 24);
}

static uint32_t demo_transform32(uint32_t value)
{
    return ((value << 7) | (value >> 25)) ^ 0x5a5aa5a5u;
}

static void write_trace_command(GowinBar *bar, uint32_t command)
{
    /*
     * The encrypted vendor BAR boundary has not yet been observed directly.
     * Submit the four reversible representations that can be introduced by
     * its known DWORD byte-swap/inversion transform.  The recorder only acts
     * on an exact command match, so the three non-matching writes are inert.
     */
    const uint32_t variants[4] = {
        command,
        byte_swap32(command),
        ~command,
        byte_swap32(~command)
    };

    for (size_t i = 0; i < 4u; ++i) {
        bar->rsv2[0] = variants[i];
        (void)bar->rsv2[0];
        __sync_synchronize();
    }
}

static int run_trace_capture(int fd, GowinBar *bar, uint32_t seed,
                             size_t bytes, const char *input_path,
                             enum capture_mode mode)
{
    uint32_t *src = MAP_FAILED;
    uint32_t *dst = MAP_FAILED;
    uint64_t src_dma = 0, dst_dma = 0;
    size_t capture_words = bytes / sizeof(uint32_t);
    size_t dump_words = TRACE_DUMP_BYTES / sizeof(uint32_t);
    size_t preamble_words = 0;
    size_t b_markers = 0;
    int b_seen[16] = {0};
    int magic_seen = 0;
    int words_seen = 0;
    int sum_low_seen = 0;
    int sum_high_seen = 0;
    int first_low_seen = 0;
    int first_high_seen = 0;
    int last_low_seen = 0;
    int last_high_seen = 0;
    int done_seen = 0;
    int fpga_overlap_seen = 0;
    uint32_t fpga_h2c_cycles = 0;
    uint32_t fpga_c2h_cycles = 0;
    uint32_t fpga_overlap_cycles = 0;
    uint16_t b5_payload[13] = {0};
    int b5_seen[13] = {0};
    int saw_rdma_busy = 0;
    int saw_wdma_busy = 0;
    int saw_both_busy = 0;
    int simultaneous_output_inverted = 0;
    size_t simultaneous_mismatches = 0;
    uint32_t expected_sum = 0;
    uint32_t expected_first = 0;
    uint32_t expected_last = 0;
    GspExpected gsp_expected = {0};
    uint32_t random_state = seed;
    int dma_uncertain = 0;
    int ret = 1;

    if (bytes < 128u || bytes > TLP_CAPTURE_BYTES ||
        (bytes % 128u) != 0u) {
        fprintf(stderr, "bytes must be 128..4096 and a multiple of 128\n");
        return 2;
    }

    if (!dma_is_idle(bar->channel[0].rdma_status) ||
        !dma_is_idle(bar->channel[0].wdma_status)) {
        fprintf(stderr, "REFUSED: DMA queue is not idle\n");
        return 3;
    }

    src_dma = request_dma_buffer(fd, 0, DMA_BUFFER_SIZE);
    if (!src_dma) { perror("request trace TX buffer"); return 4; }
    src = map_dma_buffer(fd, 0, DMA_BUFFER_SIZE);
    if (src == MAP_FAILED) { perror("map trace TX buffer"); goto cleanup_safe; }
    dst_dma = request_dma_buffer(fd, 1, DMA_BUFFER_SIZE);
    if (!dst_dma) { perror("request trace RX buffer"); goto cleanup_safe; }
    dst = map_dma_buffer(fd, 1, DMA_BUFFER_SIZE);
    if (dst == MAP_FAILED) { perror("map trace RX buffer"); goto cleanup_safe; }

    puts("[1/5] Resetting the isolated datapath once...");
    bar->ctrl = 0u;
    {
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
    bar->ctrl = 1u;
    bar->chsw = 0x00010001u;
    __sync_synchronize();

    puts("[2/5] Arming through an unused BAR word, then sending the capture pattern...");
    write_trace_command(bar, TRACE_ARM_LENGTH_PREFIX |
                             (uint32_t)capture_words);
    if (input_path) {
        FILE *input = fopen(input_path, "rb");
        if (!input) {
            perror("open server input frame");
            goto cleanup_safe;
        }
        if (fread(src, 1, bytes, input) != bytes || fgetc(input) != EOF) {
            fprintf(stderr, "server input must contain exactly %zu bytes\n",
                    bytes);
            fclose(input);
            goto cleanup_safe;
        }
        if (fclose(input) != 0) {
            perror("close server input frame");
            goto cleanup_safe;
        }
    } else {
        for (size_t i = 0; i < capture_words; ++i) {
            if (seed == 0u)
                src[i] = 0xa1000000u | (uint32_t)i;
            else
                src[i] = xorshift32(&random_state);
        }
    }
    if (mode == CAPTURE_GSP) {
        int gsp_rc = validate_gsp_frame((uint8_t *)src, bytes,
                                        &gsp_expected);
        if (gsp_rc != 0) {
            fprintf(stderr, "GSP_CPU_VALIDATION_FAIL code=%d\n", gsp_rc);
            goto cleanup_safe;
        }
        printf("GSP_CPU_VALIDATION_PASS frame=%" PRIu32
               " sections=%u base=%u transform=%u enemies=%u"
               " enemy_position_sum=%08" PRIx32 "\n",
               gsp_expected.frame_id, gsp_expected.section_count,
               gsp_expected.base_count, gsp_expected.transform_count,
               gsp_expected.enemy_count,
               gsp_expected.enemy_position_sum);
    }
    expected_first = mode == CAPTURE_TRANSFORM ?
        demo_transform32(src[0]) : src[0];
    expected_last = mode == CAPTURE_TRANSFORM ?
        demo_transform32(src[capture_words - 1u]) :
        src[capture_words - 1u];
    for (size_t i = 0; i < capture_words; ++i)
        expected_sum += mode == CAPTURE_TRANSFORM ?
            demo_transform32(src[i]) : src[i];
    printf("H2C_PATTERN: source=%s transform=%s"
           " input_first=0x%08" PRIx32 " input_last=0x%08" PRIx32
           " expected_first=0x%08" PRIx32
           " expected_last=0x%08" PRIx32 "\n",
           input_path ? input_path : "generated",
           mode == CAPTURE_TRANSFORM ? "ROL7_XOR_5A5AA5A5" :
           (mode == CAPTURE_GSP ? "GSP_PARSE" : "none"),
           src[0], src[capture_words - 1u],
           expected_first, expected_last);
    for (size_t i = 0; i < capture_words; ++i) dst[i] = POISON_WORD;
    __sync_synchronize();
    if (submit_pair(bar, src_dma, dst_dma, capture_words, 0x71u, 0x81u, 0,
                    &saw_rdma_busy, &saw_wdma_busy,
                    &saw_both_busy) != 0) {
        dma_uncertain = 1;
        goto cleanup;
    }

    if (dst[0] == 0xb2000000u) simultaneous_output_inverted = 0;
    else if (dst[0] == ~0xb2000000u) simultaneous_output_inverted = 1;
    else simultaneous_mismatches++;
    for (size_t i = 0; i < capture_words; ++i) {
        uint32_t recovered = simultaneous_output_inverted ? ~dst[i] : dst[i];
        uint32_t expected = 0xb2000000u | (uint32_t)i;
        if (recovered != expected) ++simultaneous_mismatches;
    }
    printf("SIMULTANEOUS_WINDOW: rdma_busy=%d wdma_busy=%d both_busy=%d"
           " c2h_words=%zu mismatches=%zu\n",
           saw_rdma_busy, saw_wdma_busy, saw_both_busy,
           capture_words, simultaneous_mismatches);

    if (mode == CAPTURE_GSP)
        puts("GSP_PARSER_NO_GUARD_WAIT: requesting result immediately");
    puts("[3/5] Requesting DUMP through BAR, then receiving the exact 2176-byte result frame...");
    write_trace_command(bar, TRACE_DUMP_WORD);
    for (size_t i = 0; i < dump_words; ++i) dst[i] = POISON_WORD;
    __sync_synchronize();
    bar->channel[0].wdma_dst_lo = (uint32_t)(dst_dma & 0xffffffffu);
    bar->channel[0].wdma_dst_hi = (uint32_t)(dst_dma >> 32);
    bar->channel[0].wdma_len = (uint32_t)dump_words;
    __sync_synchronize();
    bar->channel[0].wdma_tag = 0x82u;
    (void)bar->channel[0].wdma_tag;
    __sync_synchronize();
    {
        uint64_t deadline_ns = monotonic_ns() + 1000000000ull;
        for (;;) {
            uint32_t wdma_status = bar->channel[0].wdma_status;
            __sync_synchronize();
            if (dst[0] != POISON_WORD && dma_is_idle(wdma_status))
                break;
            if (wdma_status == 0xffffffffu ||
                monotonic_ns() >= deadline_ns) {
                fprintf(stderr,
                        "COMPACT_DUMP_TIMEOUT wdma=0x%08" PRIx32
                        " first=0x%08" PRIx32 "\n",
                        wdma_status, dst[0]);
                dma_uncertain = 1;
                goto cleanup;
            }
        }
    }

    puts("[4/5] Reversing replay transform and validating FPGA H2C summary plus independent B markers...");
    for (size_t i = 0; i < dump_words; ++i) {
        uint32_t value = byte_swap32(~dst[i]);
        uint32_t tag = value >> 16;
        if (tag >= 0xb500u && tag <= 0xb50cu) {
            unsigned slot = (unsigned)(tag - 0xb500u);
            b5_payload[slot] = (uint16_t)value;
            b5_seen[slot] = 1;
        }
        if (value == 0xeeee0000u) ++preamble_words;
        if (value == 0xb5000001u) magic_seen = 1;
        if (value == (0xb5010000u |
            (mode == CAPTURE_GSP ? gsp_expected.base_count :
                                   (uint32_t)capture_words))) words_seen = 1;
        if (value == (0xb5020000u |
            ((mode == CAPTURE_GSP ? gsp_expected.enemy_position_sum :
                                    expected_sum) & 0xffffu))) sum_low_seen = 1;
        if (value == (0xb5030000u |
            ((mode == CAPTURE_GSP ? gsp_expected.enemy_position_sum :
                                    expected_sum) >> 16))) sum_high_seen = 1;
        if (value == (0xb5040000u |
            ((mode == CAPTURE_GSP ? gsp_expected.frame_id :
                                    expected_first) & 0xffffu)))
            first_low_seen = 1;
        if (value == (0xb5050000u |
            ((mode == CAPTURE_GSP ? gsp_expected.frame_id :
                                    expected_first) >> 16)))
            first_high_seen = 1;
        if (value == (0xb5060000u |
            (mode == CAPTURE_GSP ? gsp_expected.enemy_count :
                                   (expected_last & 0xffffu))))
            last_low_seen = 1;
        if (value == (0xb5070000u |
            (mode == CAPTURE_GSP ? gsp_expected.transform_count :
                                   (expected_last >> 16))))
            last_high_seen = 1;
        if (value == 0xb5080001u) done_seen = 1;
        if (value == 0xb5090001u) fpga_overlap_seen = 1;
        if ((value & 0xffff0000u) == 0xb50a0000u)
            fpga_h2c_cycles = value & 0xffffu;
        if ((value & 0xffff0000u) == 0xb50b0000u)
            fpga_c2h_cycles = value & 0xffffu;
        if ((value & 0xffff0000u) == 0xb50c0000u)
            fpga_overlap_cycles = value & 0xffffu;
        if ((value & 0xfffffff0u) == 0xb2000000u) {
            unsigned index = value & 0xfu;
            if (!b_seen[index]) {
                b_seen[index] = 1;
                ++b_markers;
            }
        }
    }

    printf("H2C_RESULT: expected_words=%zu expected_sum=%08" PRIx32
           " magic=%d words=%d sum_low=%d sum_high=%d"
           " first=%d/%d last=%d/%d done=%d\n",
           capture_words, expected_sum, magic_seen, words_seen,
           sum_low_seen, sum_high_seen, first_low_seen, first_high_seen,
           last_low_seen, last_high_seen, done_seen);
    printf("B5_DIAG:");
    for (unsigned i = 0; i < 13u; ++i) {
        if (b5_seen[i])
            printf(" b5%02x=%04x", i, b5_payload[i]);
        else
            printf(" b5%02x=missing", i);
    }
    putchar('\n');
    if (mode == CAPTURE_GSP)
        printf("GSP_FPGA_RESULT: frame=%" PRIu32 " sections=%" PRIu32
               " base=%u transform=%u enemies=%u"
               " enemy_position_sum=%08" PRIx32
               " valid=%d error_flags=%04" PRIx32 "%04" PRIx32 "\n",
               gsp_expected.frame_id, fpga_h2c_cycles,
               gsp_expected.base_count, gsp_expected.transform_count,
               gsp_expected.enemy_count, gsp_expected.enemy_position_sum,
               fpga_overlap_seen, fpga_overlap_cycles, fpga_c2h_cycles);
    printf("C2H_RESULT: independent_b_markers=%zu/16 preamble_words=%zu"
           " dump_bytes=%u\n",
           b_markers, preamble_words, TRACE_DUMP_BYTES);
    printf("FPGA_OVERLAP_RESULT: overlap_seen=%d overlap_cycles=%" PRIu32
           " h2c_cycles=%" PRIu32 " c2h_cycles=%" PRIu32
           " cpu_both_busy=%d\n",
           fpga_overlap_seen, fpga_overlap_cycles,
           fpga_h2c_cycles, fpga_c2h_cycles, saw_both_busy);
    puts("[5/5] Releasing completed DMA buffers...");
    if (magic_seen && words_seen && sum_low_seen && sum_high_seen &&
        first_low_seen && first_high_seen && last_low_seen &&
        last_high_seen && done_seen && b_markers == 16u &&
        (mode == CAPTURE_GSP ?
            (fpga_overlap_seen &&
             fpga_h2c_cycles == gsp_expected.section_count &&
             fpga_c2h_cycles == 0u && fpga_overlap_cycles == 0u) :
            (fpga_h2c_cycles > 0u && fpga_c2h_cycles > 0u)) &&
        simultaneous_mismatches == 0u) {
        puts(mode == CAPTURE_GSP ?
             "DMA_GSP_FRAME_PARSE_AND_RETURN_PASS" :
             "DMA_SIMULTANEOUS_H2C_C2H_CONTENT_PASS");
        if (fpga_overlap_seen && fpga_overlap_cycles > 0u)
            puts("FPGA_OVERLAP_OBSERVED_PASS");
        else
            puts("FPGA_OVERLAP_NOT_OBSERVED");
        ret = 0;
    } else {
        puts("DMA_SIMULTANEOUS_H2C_C2H_CONTENT_FAIL");
        ret = 5;
    }

cleanup:
    if (dma_uncertain) {
        fprintf(stderr, "STOP: retaining DMA buffers because completion is uncertain\n");
        goto unmap_only;
    }
cleanup_safe:
    if (dst_dma) release_dma_buffer(fd, 1);
    if (src_dma) release_dma_buffer(fd, 0);
unmap_only:
    if (dst != MAP_FAILED) munmap(dst, DMA_BUFFER_SIZE);
    if (src != MAP_FAILED) munmap(src, DMA_BUFFER_SIZE);
    return ret;
}

static int run_concurrent(int fd, GowinBar *bar, size_t bytes)
{
    uint32_t *src = MAP_FAILED;
    uint32_t *dst = MAP_FAILED;
    uint64_t src_dma = 0, dst_dma = 0;
    uint32_t rdma_last = 0, wdma_last = 0;
    size_t words = bytes / sizeof(uint32_t);
    size_t mismatches = 0;
    int output_inverted = 0;
    int dma_uncertain = 0;
    int ret = 1;
    uint64_t submit_ns, rdma_done_ns = 0, wdma_done_ns = 0;
    uint64_t deadline_ns;
    uint32_t wdma_after_arm;
    uint32_t rdma_after_submit, wdma_after_submit;
    int saw_rdma_busy = 0, saw_wdma_busy = 0, saw_both_busy = 0;

    if (bytes < 128u || bytes > DMA_BUFFER_SIZE || (bytes % 128u) != 0u) {
        fprintf(stderr, "bytes must be 128..4096 and a multiple of 128\n");
        return 2;
    }
    if (!dma_is_idle(bar->channel[0].rdma_status) ||
        !dma_is_idle(bar->channel[0].wdma_status)) {
        fprintf(stderr, "REFUSED: DMA queue is not idle\n");
        return 3;
    }

    src_dma = request_dma_buffer(fd, 0, DMA_BUFFER_SIZE);
    if (!src_dma) { perror("request TX buffer"); return 4; }
    src = map_dma_buffer(fd, 0, DMA_BUFFER_SIZE);
    if (src == MAP_FAILED) { perror("map TX buffer"); goto cleanup_safe; }
    dst_dma = request_dma_buffer(fd, 1, DMA_BUFFER_SIZE);
    if (!dst_dma) { perror("request RX buffer"); goto cleanup_safe; }
    dst = map_dma_buffer(fd, 1, DMA_BUFFER_SIZE);
    if (dst == MAP_FAILED) { perror("map RX buffer"); goto cleanup_safe; }

    fill_pattern_a(src, words);
    for (size_t i = 0; i < words; ++i) dst[i] = POISON_WORD;
    __sync_synchronize();

    printf("TX_A: bytes=%zu dma=0x%016" PRIx64 " crc=0x%08" PRIx32 "\n",
           bytes, src_dma, crc32_bytes((const uint8_t *)src, bytes));
    printf("RX_B: bytes=%zu dma=0x%016" PRIx64 "\n", bytes, dst_dma);

    bar->ctrl = 0u;
    {
        struct timespec reset_pause = {0, 1000000L};
        nanosleep(&reset_pause, NULL);
    }
    bar->ctrl = 1u;
    bar->chsw = 0x00010001u;
    __sync_synchronize();

    /*
     * Treat every --concurrent invocation as a new C2H frame.  Send ARM only
     * after the datapath reset/re-enable sequence so the producer's segment
     * index cannot be cleared and then overwritten by the control reset.
     */
    write_trace_command(bar, TRACE_ARM_WORD);
    {
        struct timespec arm_pause = {0, 1000000L};
        nanosleep(&arm_pause, NULL);
    }
    puts("CONCURRENT_FRAME_RESET_ARMED");

    /* Configure both directions, then submit H2C immediately before C2H.
     * The vendor datapath does not stall an early C2H request while waiting
     * for H2C payload, so C2H-first can consume zero data. Both buffers remain
     * owned by DMA until both completions arrive. */
    bar->channel[0].wdma_dst_lo = (uint32_t)(dst_dma & 0xffffffffu);
    bar->channel[0].wdma_dst_hi = (uint32_t)(dst_dma >> 32);
    bar->channel[0].wdma_len = (uint32_t)words;
    bar->channel[0].rdma_src_lo = (uint32_t)(src_dma & 0xffffffffu);
    bar->channel[0].rdma_src_hi = (uint32_t)(src_dma >> 32);
    bar->channel[0].rdma_len = (uint32_t)words;
    __sync_synchronize();
    submit_ns = monotonic_ns();
    bar->channel[0].rdma_tag = 0x51u;
    (void)bar->channel[0].rdma_tag;
    __sync_synchronize();
    rdma_after_submit = bar->channel[0].rdma_status;

    bar->channel[0].wdma_tag = 0x61u;
    (void)bar->channel[0].wdma_tag;
    __sync_synchronize();
    wdma_after_arm = bar->channel[0].wdma_status;
    wdma_after_submit = bar->channel[0].wdma_status;

    printf("SUBMITTED: wdma_after_arm=0x%08" PRIx32
           " rdma_after_submit=0x%08" PRIx32
           " wdma_after_submit=0x%08" PRIx32 "\n",
           wdma_after_arm, rdma_after_submit, wdma_after_submit);
    if (!dma_is_idle(rdma_after_submit)) saw_rdma_busy = 1;
    if (!dma_is_idle(wdma_after_arm) || !dma_is_idle(wdma_after_submit))
        saw_wdma_busy = 1;
    if (!dma_is_idle(rdma_after_submit) && !dma_is_idle(wdma_after_submit))
        saw_both_busy = 1;

    /* Observe both engines in one polling loop.  This avoids serializing the
     * proof by waiting for one direction before looking at the other. */
    deadline_ns = submit_ns + 1000000000ull;
    for (;;) {
        uint64_t now_ns;
        int rdma_idle, wdma_idle;

        __sync_synchronize();
        rdma_last = bar->channel[0].rdma_status;
        wdma_last = bar->channel[0].wdma_status;
        now_ns = monotonic_ns();
        rdma_idle = dma_is_idle(rdma_last);
        wdma_idle = dma_is_idle(wdma_last);

        if (!rdma_idle) saw_rdma_busy = 1;
        if (!wdma_idle) saw_wdma_busy = 1;
        if (!rdma_idle && !wdma_idle) saw_both_busy = 1;
        if (rdma_idle && rdma_done_ns == 0) rdma_done_ns = now_ns;
        if (wdma_idle && wdma_done_ns == 0) wdma_done_ns = now_ns;
        if (rdma_idle && wdma_idle) break;
        if (now_ns >= deadline_ns) {
            fprintf(stderr,
                    "DMA_TIMEOUT rdma=0x%08" PRIx32
                    " wdma=0x%08" PRIx32 "\n",
                    rdma_last, wdma_last);
            dma_uncertain = 1;
            goto cleanup;
        }
    }
    __sync_synchronize();

    if (dst[0] == 0xb2000000u) output_inverted = 0;
    else if (dst[0] == ~0xb2000000u) output_inverted = 1;
    else {
        fprintf(stderr, "RX marker invalid: raw[0]=0x%08" PRIx32 "\n", dst[0]);
        mismatches++;
    }

    for (size_t i = 0; i < words; ++i) {
        uint32_t recovered = output_inverted ? ~dst[i] : dst[i];
        uint32_t expected = 0xb2000000u | (uint32_t)i;
        if (recovered != expected) {
            if (mismatches < 8u)
                fprintf(stderr, "B mismatch[%zu]: got=0x%08" PRIx32
                                " expected=0x%08" PRIx32 "\n",
                        i, recovered, expected);
            mismatches++;
        }
        dst[i] = recovered;
    }

    printf("CONCURRENCY_OBSERVED: rdma_busy=%d wdma_busy=%d both_busy=%d\n",
           saw_rdma_busy, saw_wdma_busy, saw_both_busy);
    printf("COMPLETION: RDMA=%" PRIu64 "us WDMA=%" PRIu64
           "us after submit, polarity=%s\n",
           (rdma_done_ns - submit_ns) / 1000u,
           (wdma_done_ns - submit_ns) / 1000u,
           output_inverted ? "inverted" : "normal");
    printf("RX_B: first=0x%08" PRIx32 " last=0x%08" PRIx32
           " crc=0x%08" PRIx32 " mismatches=%zu\n",
           dst[0], dst[words - 1u],
           crc32_bytes((const uint8_t *)dst, bytes), mismatches);

    if (mismatches == 0u) {
        puts("CONCURRENT_TX_FPGA_CHECK_PASS");
        puts("CONCURRENT_RX_CPU_CHECK_PASS");
        if (saw_both_busy) {
            puts("CONCURRENT_OVERLAP_OBSERVED_PASS");
            ret = 0;
        } else {
            puts("CONCURRENT_DATA_PASS_OVERLAP_NOT_OBSERVED");
            ret = 6;
        }
    } else {
        puts("CONCURRENT_DATA_FAIL");
        ret = 5;
    }

cleanup:
    if (dma_uncertain) {
        fprintf(stderr, "STOP: retaining DMA buffers because completion is uncertain\n");
        goto unmap_only;
    }
cleanup_safe:
    if (dst_dma) release_dma_buffer(fd, 1);
    if (src_dma) release_dma_buffer(fd, 0);
unmap_only:
    if (dst != MAP_FAILED) munmap(dst, DMA_BUFFER_SIZE);
    if (src != MAP_FAILED) munmap(src, DMA_BUFFER_SIZE);
    return ret;
}

static void usage(const char *program)
{
    fprintf(stderr,
            "Usage:\n"
            "  sudo %s --status\n"
            "  sudo %s --tx-only [128..4096 bytes, multiple of 128]\n"
            "  sudo %s --rx-drain [same byte count as the preceding tx-only]\n"
            "  sudo %s --concurrent [128..4096 bytes, multiple of 128]\n"
            "  sudo %s --trace-capture\n"
            "  sudo %s --simultaneous-content [32-bit seed] [128..4096 bytes]\n"
            "  sudo %s --server-transform <exactly-4096-byte-file>\n"
            "  sudo %s --gsp-analyze <128-aligned-GSP-frame>\n",
            program, program, program, program, program, program, program,
            program);
}

int main(int argc, char **argv)
{
    int fd;
    GowinBar *bar;
    int ret;

    if (argc < 2) {
        usage(argv[0]);
        return 2;
    }

    fd = open_device();
    if (fd < 0) {
        perror("open /dev/gowin_pcie_demo or /dev/gowin_pcie_bar_0");
        return 1;
    }
    bar = map_bar0(fd);
    if (bar == MAP_FAILED) {
        perror("mmap BAR0");
        close(fd);
        return 1;
    }

    if (strcmp(argv[1], "--status") == 0 && argc == 2) {
        ret = run_status(fd, bar);
    } else if (strcmp(argv[1], "--tx-only") == 0 && argc <= 3) {
        size_t bytes = DMA_BUFFER_SIZE;
        if (argc == 3) {
            char *end = NULL;
            unsigned long parsed = strtoul(argv[2], &end, 0);
            if (!end || *end != '\0') {
                usage(argv[0]);
                ret = 2;
                goto out;
            }
            bytes = (size_t)parsed;
        }
        ret = run_tx_only(fd, bar, bytes);
    } else if (strcmp(argv[1], "--rx-drain") == 0 && argc <= 3) {
        size_t bytes = DMA_BUFFER_SIZE;
        if (argc == 3) {
            char *end = NULL;
            unsigned long parsed = strtoul(argv[2], &end, 0);
            if (!end || *end != '\0') {
                usage(argv[0]);
                ret = 2;
                goto out;
            }
            bytes = (size_t)parsed;
        }
        ret = run_rx_drain(fd, bar, bytes);
    } else if (strcmp(argv[1], "--concurrent") == 0 && argc <= 3) {
        size_t bytes = 128u;
        if (argc == 3) {
            char *end = NULL;
            unsigned long parsed = strtoul(argv[2], &end, 0);
            if (!end || *end != '\0') {
                usage(argv[0]);
                ret = 2;
                goto out;
            }
            bytes = (size_t)parsed;
        }
        ret = run_concurrent(fd, bar, bytes);
    } else if (strcmp(argv[1], "--trace-capture") == 0 && argc == 2) {
        ret = run_trace_capture(fd, bar, 0u, TLP_CAPTURE_BYTES, NULL, 0);
    } else if (strcmp(argv[1], "--simultaneous-content") == 0 && argc <= 4) {
        uint32_t seed = 0u;
        size_t bytes = TLP_CAPTURE_BYTES;
        if (argc >= 3) {
            char *end = NULL;
            unsigned long parsed;
            errno = 0;
            parsed = strtoul(argv[2], &end, 0);
            if (errno != 0 || !end || *end != '\0' || parsed > UINT32_MAX) {
                usage(argv[0]);
                ret = 2;
                goto out;
            }
            seed = (uint32_t)parsed;
        }
        if (argc == 4) {
            char *end = NULL;
            unsigned long parsed;
            errno = 0;
            parsed = strtoul(argv[3], &end, 0);
            if (errno != 0 || !end || *end != '\0') {
                usage(argv[0]);
                ret = 2;
                goto out;
            }
            bytes = (size_t)parsed;
        }
        ret = run_trace_capture(fd, bar, seed, bytes, NULL, 0);
    } else if (strcmp(argv[1], "--server-transform") == 0 && argc == 3) {
        ret = run_trace_capture(fd, bar, 0u, TLP_CAPTURE_BYTES,
                                argv[2], CAPTURE_TRANSFORM);
    } else if (strcmp(argv[1], "--gsp-analyze") == 0 && argc == 3) {
        struct stat input_stat;
        if (stat(argv[2], &input_stat) != 0 || input_stat.st_size < 128 ||
            input_stat.st_size > (off_t)GSP_PROFILE_P4096_BYTES ||
            (input_stat.st_size % GSP_DMA_ALIGNMENT) != 0) {
            fprintf(stderr,
                    "GSP file must be 128..4096 bytes and 128-byte aligned\n");
            ret = 2;
        } else {
            ret = run_trace_capture(fd, bar, 0u,
                                    (size_t)input_stat.st_size,
                                    argv[2], CAPTURE_GSP);
        }
    } else {
        usage(argv[0]);
        ret = 2;
    }

out:
    munmap(bar, BAR_SIZE);
    close(fd);
    return ret;
}
