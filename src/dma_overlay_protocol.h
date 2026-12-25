#pragma once

#include <cstddef>
#include <cstdint>

constexpr std::uint32_t DmaOverlayMagic = 0x4f454d44u; // "DMEO" in little endian.
constexpr std::uint32_t DmaOverlayVersion = 1;
constexpr std::uint32_t DmaOverlayStatusRequest = 0;
constexpr std::uint32_t DmaOverlayStatusDmaOk = 1;
constexpr std::size_t DmaOverlayMaxEnemies = 254;
constexpr std::uint32_t DmaOverlayPlayerBit = 0x80000000u;
constexpr const char *DmaOverlaySocketPath = "/run/boundaryfps-dma-overlay.sock";

#pragma pack(push, 1)
struct DmaOverlayEnemy {
    std::uint32_t id = 0;
    float x = 0;
    float y = 0;
    float z = 0;
};

struct DmaOverlayFrame {
    std::uint32_t magic = DmaOverlayMagic;
    std::uint32_t version = DmaOverlayVersion;
    std::uint32_t sequence = 0;
    std::uint32_t enemyCount = 0;
    std::uint32_t status = DmaOverlayStatusRequest;
    DmaOverlayEnemy enemies[DmaOverlayMaxEnemies]{};
    std::uint8_t reserved[8]{};
    std::uint32_t crc32 = 0;
};
#pragma pack(pop)

static_assert(sizeof(DmaOverlayEnemy) == 16, "DMA overlay enemy layout changed");
static_assert(sizeof(DmaOverlayFrame) == 4096, "DMA overlay frame must remain one 4 KiB command");

inline std::uint32_t dmaOverlayCrc32(const void *data, std::size_t bytes) {
    auto crc = 0xffffffffu;
    const auto *p = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xffffffffu;
}

inline void dmaOverlaySeal(DmaOverlayFrame &frame) {
    frame.crc32 = 0;
    frame.crc32 = dmaOverlayCrc32(&frame, offsetof(DmaOverlayFrame, crc32));
}

inline bool dmaOverlayValid(const DmaOverlayFrame &frame) {
    return frame.magic == DmaOverlayMagic && frame.version == DmaOverlayVersion &&
           frame.enemyCount <= DmaOverlayMaxEnemies &&
           frame.crc32 == dmaOverlayCrc32(&frame, offsetof(DmaOverlayFrame, crc32));
}
