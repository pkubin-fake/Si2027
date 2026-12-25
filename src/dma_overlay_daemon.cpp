#include "dma_overlay_protocol.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/ioctl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
constexpr std::size_t DmaBufferBytes = 4 * 1024 * 1024;
constexpr std::size_t BarBytes = 4096;
constexpr std::uint32_t DmaIdleMask = 0xc0000000u;
constexpr std::uint32_t DmaIdleValue = 0xc0000000u;

#define GOWIN_SWITCH_BAR_OR_MEM _IOW('G', 0x5, unsigned long)
#define GOWIN_REQUEST_DMA_MEM _IOWR('G', 0x6, unsigned long)
#define GOWIN_RELEASE_DMA_MEM _IOW('G', 0x7, unsigned long)

struct GowinIoctlParam {
    union {
        std::uint32_t argv[8];
        struct {
            std::int32_t dmaIdx;
            std::uint32_t dmaSize;
            std::uint32_t dmaRealloc;
            std::uint32_t reserved;
            void *dmaAddr;
            std::uint64_t dmaHandle;
        };
        struct {
            std::int32_t index;
            std::uint32_t dmaSelect;
        };
    };
};

struct GowinBar {
    volatile std::uint32_t ctrl;
    volatile std::uint32_t chsw;
    volatile std::uint32_t intr;
    volatile std::uint32_t aclr;
    volatile std::uint32_t ista;
    volatile std::uint32_t reserved1[3];
    volatile std::uint32_t devctrl;
    volatile std::uint32_t reserved2[55];
    struct Channel {
        volatile std::uint32_t rdmaSrcLo;
        volatile std::uint32_t rdmaSrcHi;
        volatile std::uint32_t rdmaLen;
        volatile std::uint32_t rdmaTag;
        volatile std::uint32_t rdmaInterruptLevel;
        volatile std::uint32_t rdmaStatus;
        volatile std::uint32_t rdmaReserved[58];
        volatile std::uint32_t wdmaDstLo;
        volatile std::uint32_t wdmaDstHi;
        volatile std::uint32_t wdmaLen;
        volatile std::uint32_t wdmaTag;
        volatile std::uint32_t wdmaInterruptLevel;
        volatile std::uint32_t wdmaStatus;
        volatile std::uint32_t wdmaReserved[58];
    } channel[8];
};

volatile std::sig_atomic_t running = 1;

void stopSignal(int) {
    running = 0;
}

bool dmaIdle(std::uint32_t status) {
    return status != 0xffffffffu && (status & DmaIdleMask) == DmaIdleValue;
}

bool waitIdle(volatile std::uint32_t *status, unsigned timeoutUs, std::uint32_t &last) {
    while (timeoutUs-- > 0) {
        __sync_synchronize();
        last = *status;
        if (dmaIdle(last))
            return true;
        if (last == 0xffffffffu)
            return false;
        usleep(1);
    }
    return false;
}

bool readExact(int fd, void *data, std::size_t bytes) {
    auto *out = static_cast<std::uint8_t *>(data);
    while (bytes > 0) {
        const auto got = ::read(fd, out, bytes);
        if (got == 0)
            return false;
        if (got < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        out += got;
        bytes -= std::size_t(got);
    }
    return true;
}

bool writeExact(int fd, const void *data, std::size_t bytes) {
    const auto *in = static_cast<const std::uint8_t *>(data);
    while (bytes > 0) {
        const auto sent = ::write(fd, in, bytes);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        in += sent;
        bytes -= std::size_t(sent);
    }
    return true;
}

bool switchMapping(int fd, bool bar, int index) {
    GowinIoctlParam parameter{};
    // Driver UAPI uses 0 for BAR and 1 for coherent DMA memory.
    parameter.dmaSelect = bar ? 0u : 1u;
    parameter.index = index;
    return ioctl(fd, GOWIN_SWITCH_BAR_OR_MEM, &parameter) == 0;
}

std::uint64_t requestBuffer(int fd, int index) {
    GowinIoctlParam parameter{};
    parameter.dmaIdx = index;
    parameter.dmaSize = DmaBufferBytes;
    parameter.dmaRealloc = 0;
    if (ioctl(fd, GOWIN_REQUEST_DMA_MEM, &parameter) != 0)
        return 0;
    return parameter.dmaHandle;
}

bool releaseBuffer(int fd, int index) {
    GowinIoctlParam parameter{};
    parameter.dmaIdx = index;
    return ioctl(fd, GOWIN_RELEASE_DMA_MEM, &parameter) == 0;
}

void *mapSelected(int fd, bool bar, int index, std::size_t bytes) {
    if (!switchMapping(fd, bar, index))
        return MAP_FAILED;
    return mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
}

bool roundTrip(GowinBar *bar, std::uint64_t srcDma, std::uint64_t dstDma,
               volatile std::uint32_t *src, volatile std::uint32_t *dst,
               const DmaOverlayFrame &request, DmaOverlayFrame &response) {
    auto &channel = bar->channel[0];
    if (!dmaIdle(channel.rdmaStatus) || !dmaIdle(channel.wdmaStatus)) {
        std::fprintf(stderr, "DMA_BUSY rdma=0x%08x wdma=0x%08x\n",
                     channel.rdmaStatus, channel.wdmaStatus);
        return false;
    }

    const auto *words = reinterpret_cast<const std::uint32_t *>(&request);
    constexpr std::size_t wordCount = sizeof(DmaOverlayFrame) / sizeof(std::uint32_t);
    for (std::size_t i = 0; i < wordCount; ++i) {
        src[i] = words[i];
        dst[i] = 0xccccccccu;
    }
    __sync_synchronize();

    const std::uint32_t tag = request.sequence % 31u + 1u;
    channel.rdmaSrcLo = std::uint32_t(srcDma);
    channel.rdmaSrcHi = std::uint32_t(srcDma >> 32);
    channel.rdmaLen = wordCount;
    __sync_synchronize();
    channel.rdmaTag = tag;
    (void)channel.rdmaTag;

    std::uint32_t last = 0;
    if (!waitIdle(&channel.rdmaStatus, 1000000, last)) {
        std::fprintf(stderr, "H2C_TIMEOUT status=0x%08x\n", last);
        return false;
    }

    channel.wdmaDstLo = std::uint32_t(dstDma);
    channel.wdmaDstHi = std::uint32_t(dstDma >> 32);
    channel.wdmaLen = wordCount;
    __sync_synchronize();
    channel.wdmaTag = tag;
    (void)channel.wdmaTag;
    if (!waitIdle(&channel.wdmaStatus, 1000000, last)) {
        std::fprintf(stderr, "C2H_TIMEOUT status=0x%08x\n", last);
        return false;
    }

    bool complete = false;
    for (unsigned attempt = 0; attempt < 100000; ++attempt) {
        __sync_synchronize();
        complete = true;
        for (std::size_t i = 0; i < wordCount; ++i)
            if (dst[i] != ~words[i]) {
                complete = false;
                break;
            }
        if (complete)
            break;
        usleep(1);
    }
    if (!complete) {
        std::fprintf(stderr, "C2H_CONTENT_MISMATCH sequence=%u\n", request.sequence);
        return false;
    }

    auto *responseWords = reinterpret_cast<std::uint32_t *>(&response);
    for (std::size_t i = 0; i < wordCount; ++i)
        responseWords[i] = ~dst[i];
    if (std::memcmp(&response, &request, sizeof(request)) != 0) {
        std::fprintf(stderr, "ROUND_TRIP_COMPARE_FAILED sequence=%u\n", request.sequence);
        return false;
    }
    response.status = DmaOverlayStatusDmaOk;
    dmaOverlaySeal(response);
    return true;
}
} // namespace

int main(int argc, char **argv) {
    std::signal(SIGINT, stopSignal);
    std::signal(SIGTERM, stopSignal);

    const int device = open("/dev/gowin_pcie_demo", O_RDWR | O_CLOEXEC);
    if (device < 0) {
        std::perror("open /dev/gowin_pcie_demo");
        return 1;
    }

    if (argc == 2 && std::strcmp(argv[1], "--recover-stale-buffers") == 0) {
        auto *bar = static_cast<GowinBar *>(mapSelected(device, true, 0, BarBytes));
        if (bar == MAP_FAILED) {
            std::perror("mmap BAR for recovery");
            close(device);
            return 1;
        }
        const std::uint32_t rdma = bar->channel[0].rdmaStatus;
        const std::uint32_t wdma = bar->channel[0].wdmaStatus;
        munmap(bar, BarBytes);
        if (!dmaIdle(rdma) || !dmaIdle(wdma)) {
            std::fprintf(stderr,
                         "RECOVERY_REFUSED DMA not idle rdma=0x%08x wdma=0x%08x\n",
                         rdma, wdma);
            close(device);
            return 3;
        }
        const bool releasedDst = releaseBuffer(device, 1);
        const bool releasedSrc = releaseBuffer(device, 0);
        std::printf("RECOVERY_RELEASE rdma=0x%08x wdma=0x%08x src=%s dst=%s\n",
                    rdma, wdma, releasedSrc ? "released" : "not-allocated",
                    releasedDst ? "released" : "not-allocated");
        close(device);
        return 0;
    }

    const auto srcDma = requestBuffer(device, 0);
    const auto dstDma = requestBuffer(device, 1);
    if (!srcDma || !dstDma) {
        std::perror("request DMA buffers");
        close(device);
        return 1;
    }
    auto *src = static_cast<volatile std::uint32_t *>(mapSelected(device, false, 0, DmaBufferBytes));
    auto *dst = static_cast<volatile std::uint32_t *>(mapSelected(device, false, 1, DmaBufferBytes));
    auto *bar = static_cast<GowinBar *>(mapSelected(device, true, 0, BarBytes));
    if (src == MAP_FAILED || dst == MAP_FAILED || bar == MAP_FAILED) {
        std::perror("mmap DMA/BAR");
        if (dst != MAP_FAILED)
            munmap(const_cast<std::uint32_t *>(dst), DmaBufferBytes);
        if (src != MAP_FAILED)
            munmap(const_cast<std::uint32_t *>(src), DmaBufferBytes);
        if (bar != MAP_FAILED)
            munmap(bar, BarBytes);
        releaseBuffer(device, 1);
        releaseBuffer(device, 0);
        close(device);
        return 1;
    }
    if (!dmaIdle(bar->channel[0].rdmaStatus) || !dmaIdle(bar->channel[0].wdmaStatus)) {
        std::fprintf(stderr, "STARTUP_DMA_NOT_IDLE rdma=0x%08x wdma=0x%08x\n",
                     bar->channel[0].rdmaStatus, bar->channel[0].wdmaStatus);
        return 2;
    }
    bar->ctrl = 1;
    bar->chsw = 0x00010001u;
    __sync_synchronize();

    const int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server < 0) {
        std::perror("socket");
        return 1;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, DmaOverlaySocketPath, sizeof(address.sun_path) - 1);
    unlink(DmaOverlaySocketPath);
    if (bind(server, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
        chmod(DmaOverlaySocketPath, 0666) != 0 || listen(server, 2) != 0) {
        std::perror("bind/listen DMA overlay socket");
        return 1;
    }

    std::printf("DMA_OVERLAY_READY socket=%s frame_bytes=%zu rdma=0x%08x wdma=0x%08x\n",
                DmaOverlaySocketPath, sizeof(DmaOverlayFrame), bar->channel[0].rdmaStatus,
                bar->channel[0].wdmaStatus);
    std::fflush(stdout);
    std::uint64_t completed = 0;
    bool uncertain = false;
    while (running && !uncertain) {
        pollfd listener{server, POLLIN, 0};
        const int ready = poll(&listener, 1, 250);
        if (!running)
            break;
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            std::perror("poll");
            break;
        }
        if (ready == 0)
            continue;
        const int client = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR)
                continue;
            std::perror("accept");
            break;
        }
        while (running) {
            pollfd peer{client, POLLIN, 0};
            const int dataReady = poll(&peer, 1, 250);
            if (!running)
                break;
            if (dataReady < 0) {
                if (errno == EINTR)
                    continue;
                std::perror("poll client");
                break;
            }
            if (dataReady == 0)
                continue;
            if (peer.revents & (POLLERR | POLLHUP | POLLNVAL))
                break;
            DmaOverlayFrame request{};
            if (!readExact(client, &request, sizeof(request)))
                break;
            if (!dmaOverlayValid(request) || request.status != DmaOverlayStatusRequest) {
                std::fprintf(stderr, "INVALID_REQUEST sequence=%u count=%u\n",
                             request.sequence, request.enemyCount);
                break;
            }
            DmaOverlayFrame response{};
            const auto started = std::chrono::steady_clock::now();
            if (!roundTrip(bar, srcDma, dstDma, src, dst, request, response)) {
                uncertain = !dmaIdle(bar->channel[0].rdmaStatus) ||
                            !dmaIdle(bar->channel[0].wdmaStatus);
                break;
            }
            if (!writeExact(client, &response, sizeof(response)))
                break;
            ++completed;
            if (completed == 1 || completed % 600 == 0) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - started)
                                    .count();
                std::printf("DMA_OVERLAY_FRAME sequence=%u enemies=%u usec=%lld completed=%llu\n",
                            request.sequence, request.enemyCount, static_cast<long long>(us),
                            static_cast<unsigned long long>(completed));
                std::fflush(stdout);
            }
        }
        close(client);
    }

    close(server);
    unlink(DmaOverlaySocketPath);
    if (uncertain) {
        std::fprintf(stderr, "DMA_STATE_UNCERTAIN buffers retained; reboot before retry\n");
        return 3;
    }
    if (dmaIdle(bar->channel[0].rdmaStatus) && dmaIdle(bar->channel[0].wdmaStatus)) {
        munmap(const_cast<std::uint32_t *>(dst), DmaBufferBytes);
        munmap(const_cast<std::uint32_t *>(src), DmaBufferBytes);
        munmap(bar, BarBytes);
        releaseBuffer(device, 1);
        releaseBuffer(device, 0);
    }
    close(device);
    return 0;
}
