#ifndef GAME_SNAPSHOT_V1_H
#define GAME_SNAPSHOT_V1_H

#include <stdint.h>

#if defined(_MSC_VER)
#pragma pack(push, 1)
#define GSP_PACKED
#else
#define GSP_PACKED __attribute__((packed))
#endif

#define GSP_MAGIC                   UINT32_C(0x31505347) /* "GSP1" LE */
#define GSP_VERSION_MAJOR           UINT16_C(1)
#define GSP_VERSION_MINOR           UINT16_C(0)
#define GSP_FRAME_HEADER_BYTES      UINT16_C(64)
#define GSP_SECTION_DESC_BYTES      UINT16_C(32)
#define GSP_DMA_ALIGNMENT           UINT32_C(128)
#define GSP_PROFILE_P4096_BYTES     UINT32_C(4096)

/* Frame flags. */
#define GSP_FRAME_F_LITTLE_ENDIAN   UINT32_C(0x00000001)
#define GSP_FRAME_F_CRC32           UINT32_C(0x00000002)
#define GSP_FRAME_F_FRAGMENTED      UINT32_C(0x00000004)
#define GSP_FRAME_F_LAST_FRAGMENT   UINT32_C(0x00000008)

/* Section flags. */
#define GSP_SECTION_F_REQUIRED      UINT32_C(0x00000001)
#define GSP_SECTION_F_MULTI         UINT32_C(0x00000002)
#define GSP_SECTION_F_SORTED_ID     UINT32_C(0x00000004)
#define GSP_SECTION_F_CRC32         UINT32_C(0x00000008)

enum gsp_section_type {
    GSP_SEC_FRAME_CONTEXT      = 0x0001,
    GSP_SEC_CAMERA_STATE       = 0x0010,
    GSP_SEC_LOCAL_PLAYER       = 0x0020,
    GSP_SEC_ENTITY_BASE        = 0x0100,
    GSP_SEC_ENTITY_TRANSFORM   = 0x0110,
    GSP_SEC_ENTITY_COMBAT      = 0x0120,
    GSP_SEC_WORLD_OBJECT       = 0x0200,
    GSP_SEC_ANALYSIS_CONFIG    = 0x0300,

    GSP_SEC_TARGET_RESULT      = 0x8000,
    GSP_SEC_ANALYSIS_TELEMETRY = 0x8010,
    GSP_SEC_ERROR_REPORT       = 0x80f0
};

enum gsp_entity_flags {
    GSP_ENTITY_F_ACTIVE        = 0x00000001,
    GSP_ENTITY_F_ALIVE         = 0x00000002,
    GSP_ENTITY_F_PLAYER        = 0x00000004,
    GSP_ENTITY_F_NPC           = 0x00000008,
    GSP_ENTITY_F_VISIBLE_HINT  = 0x00000010
};

enum gsp_result_flags {
    GSP_RESULT_F_VALID         = 0x00000001,
    GSP_RESULT_F_ENEMY         = 0x00000002,
    GSP_RESULT_F_IN_FRONT      = 0x00000004,
    GSP_RESULT_F_ON_SCREEN     = 0x00000008,
    GSP_RESULT_F_HIGHLIGHT     = 0x00000010
};

/* All multibyte fields are little-endian.  Offsets are relative to the first
 * byte of this header.  Each transmitted fragment owns its own directory. */
typedef struct GSP_PACKED gsp_frame_header_v1 {
    uint32_t magic;
    uint16_t version_major;
    uint16_t version_minor;
    uint16_t header_bytes;
    uint16_t descriptor_bytes;
    uint32_t total_bytes;
    uint32_t frame_id;
    uint32_t flags;
    uint64_t timestamp_ns;
    uint16_t section_count;
    uint16_t reserved0;
    uint32_t directory_offset;
    uint32_t payload_offset;
    uint32_t header_crc32;
    uint32_t frame_crc32;
    uint32_t source_id;
    uint16_t fragment_index;
    uint16_t fragment_count;
    uint32_t reserved1;
} gsp_frame_header_v1;

typedef struct GSP_PACKED gsp_section_desc_v1 {
    uint16_t section_type;
    uint16_t section_version;
    uint32_t flags;
    uint32_t offset;
    uint32_t bytes;
    uint16_t record_bytes;
    uint16_t reserved0;
    uint32_t record_count;
    uint32_t crc32;
    uint32_t reserved1;
} gsp_section_desc_v1;

typedef struct GSP_PACKED gsp_frame_context_v1 {
    uint64_t simulation_tick;
    uint32_t delta_time_us;
    uint32_t world_id;
    uint32_t game_state;
    uint32_t reserved[3];
} gsp_frame_context_v1;

/* Matrix coefficients use signed Q4.28. Positions and distances use signed
 * Q16.16. Angles elsewhere use signed centidegrees. */
typedef struct GSP_PACKED gsp_camera_state_v1 {
    int32_t view_projection_q4_28[16];
    int32_t position_q16_16[3];
    int32_t forward_q16_16[3];
    uint16_t viewport_width;
    uint16_t viewport_height;
    int32_t vertical_fov_q16_16;
} gsp_camera_state_v1;

typedef struct GSP_PACKED gsp_local_player_v1 {
    uint32_t entity_id;
    uint16_t team_id;
    uint16_t state;
    int32_t position_q16_16[3];
    int32_t view_yaw_centideg;
    int32_t view_pitch_centideg;
    uint32_t flags;
} gsp_local_player_v1;

typedef struct GSP_PACKED gsp_entity_base_v1 {
    uint32_t entity_id;
    uint16_t entity_type;
    uint16_t team_id;
    uint32_t flags;
    uint32_t name_hash;
} gsp_entity_base_v1;

typedef struct GSP_PACKED gsp_entity_transform_v1 {
    uint32_t entity_id;
    int32_t position_q16_16[3];
    int32_t velocity_q16_16[3];
    int16_t yaw_centideg;
    int16_t pitch_centideg;
} gsp_entity_transform_v1;

typedef struct GSP_PACKED gsp_entity_combat_v1 {
    uint32_t entity_id;
    uint16_t health;
    uint16_t health_max;
    uint16_t armor;
    uint16_t armor_max;
    uint16_t weapon_id;
    uint16_t combat_state;
} gsp_entity_combat_v1;

typedef struct GSP_PACKED gsp_analysis_config_v1 {
    int32_t max_distance_q16_16;
    uint16_t minimum_health;
    uint16_t relation_mask;
    int32_t screen_margin_q16_16;
    uint32_t highlight_flags;
    uint32_t highlight_rgba;
    uint16_t max_results;
    uint16_t reserved0;
    uint32_t reserved[2];
} gsp_analysis_config_v1;

typedef struct GSP_PACKED gsp_target_result_v1 {
    uint32_t entity_id;
    uint32_t result_flags;
    int32_t screen_x_q16_16;
    int32_t screen_y_q16_16;
    int32_t depth_q16_16;
    int32_t distance_q16_16;
    int32_t score_q16_16;
    uint32_t highlight_rgba;
} gsp_target_result_v1;

typedef struct GSP_PACKED gsp_analysis_telemetry_v1 {
    uint32_t frame_id;
    uint32_t input_entities;
    uint32_t output_targets;
    uint32_t fpga_cycles;
    uint32_t error_flags;
    uint32_t reserved[3];
} gsp_analysis_telemetry_v1;

#if defined(_MSC_VER)
#pragma pack(pop)
#endif

#if defined(__cplusplus)
#define GSP_STATIC_ASSERT(c, m) static_assert((c), m)
#else
#define GSP_STATIC_ASSERT(c, m) _Static_assert((c), m)
#endif

GSP_STATIC_ASSERT(sizeof(gsp_frame_header_v1) == 64, "frame header size");
GSP_STATIC_ASSERT(sizeof(gsp_section_desc_v1) == 32, "section desc size");
GSP_STATIC_ASSERT(sizeof(gsp_frame_context_v1) == 32, "context size");
GSP_STATIC_ASSERT(sizeof(gsp_camera_state_v1) == 96, "camera size");
GSP_STATIC_ASSERT(sizeof(gsp_local_player_v1) == 32, "local player size");
GSP_STATIC_ASSERT(sizeof(gsp_entity_base_v1) == 16, "entity base size");
GSP_STATIC_ASSERT(sizeof(gsp_entity_transform_v1) == 32, "transform size");
GSP_STATIC_ASSERT(sizeof(gsp_entity_combat_v1) == 16, "combat size");
GSP_STATIC_ASSERT(sizeof(gsp_analysis_config_v1) == 32, "config size");
GSP_STATIC_ASSERT(sizeof(gsp_target_result_v1) == 32, "target result size");
GSP_STATIC_ASSERT(sizeof(gsp_analysis_telemetry_v1) == 32, "telemetry size");

#endif
