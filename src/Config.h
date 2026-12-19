#pragma once

#include <cstdint>
#include <cstddef>
#include <glm/glm.hpp>

namespace Config {
    constexpr int64_t GAME_TICK_NS = 50000000;
    constexpr unsigned MAX_TICK_STARTS = 4;
    constexpr int SIMULATION_SLICE_MS = 4;
    constexpr unsigned RANDOM_TICK_SPEED_LIMIT = 4096;
    constexpr size_t SIMULATION_TRACE_LIMIT = 8192;
    constexpr size_t FIRE_CHECKS_PER_SECOND = 256;
    constexpr size_t BULK_EDIT_SLICE = 8192;
    // Bound door-power/mesh work when many pulses finish together.
    constexpr size_t BUTTON_TRANSITIONS_PER_TICK = 256;
constexpr size_t REDSTONE_EVENTS_PER_TICK = 4096;
constexpr size_t REDSTONE_PROPAGATION_PER_TICK = 8192;

    constexpr size_t PLUGIN_MAX_DIMENSIONS = 1024;
    constexpr size_t PLUGIN_MAX_OPERATIONS = 1024;
    constexpr size_t PLUGIN_RENDER_DATA_BUDGET = 128 * 1024 * 1024;
    constexpr size_t PLUGIN_RENDER_TARGET_BUDGET = 64 * 1024 * 1024;
    constexpr size_t PLUGIN_MAX_HUD_COMMANDS = 1024;

    constexpr float FISHING_CAST_SPEED = 12.0f;
    constexpr float FISHING_GRAVITY = 9.8f;
    constexpr uint32_t RANDOM_TICK_DRAWS_PER_TICK = 16384;
    constexpr int SIMULATION_DISTANCE = 8;
    constexpr double RANDOM_TICK_RADIUS = 128.0;
    constexpr float FISHING_MAX_DISTANCE = 32.0f;
    constexpr float FISHING_BITE_SECONDS = 1.0f;


#ifndef MINECRAFTC_VERSION_STRING
#  define MINECRAFTC_VERSION_STRING "0.0.0-Alpha"
#endif
constexpr const char* GAME_VERSION = MINECRAFTC_VERSION_STRING;

// ── Window ────────────────────────────────────────────────────────────
constexpr int   WINDOW_WIDTH    = 1280;
constexpr int   WINDOW_HEIGHT   = 720;
constexpr float FOV             = 70.0f;
constexpr float SPRINT_FOV_BOOST = 5.0f;
constexpr float BOW_FOV_REDUCTION = 12.0f;
constexpr float FOV_RESPONSE     = 8.0f;
constexpr float NEAR_PLANE      = 0.1f;
constexpr float FAR_PLANE       = 640.0f;

// ── World ─────────────────────────────────────────────────────────────
constexpr int   CHUNK_SIZE_X    = 16;
constexpr int   CHUNK_SIZE_Z    = 16;
constexpr int   WORLD_MIN_Y     = -64;
constexpr int   WORLD_MAX_Y     = 320; // exclusive
constexpr int   WORLD_HEIGHT    = WORLD_MAX_Y - WORLD_MIN_Y;
constexpr int   CHUNK_SIZE_Y    = WORLD_HEIGHT;
constexpr int   CHUNK_VOLUME    = CHUNK_SIZE_X * CHUNK_SIZE_Y * CHUNK_SIZE_Z;
inline int     RENDER_DISTANCE = 8;    // runtime-mutable (changed via Settings menu)
constexpr bool isValidWorldY(int y) { return y >= WORLD_MIN_Y && y < WORLD_MAX_Y; }
constexpr int worldYToStorageY(int y) { return y - WORLD_MIN_Y; }
constexpr int storageYToWorldY(int y) { return y + WORLD_MIN_Y; }

// ── Async generation ──────────────────────────────────────────────────
constexpr int   MESH_UPLOADS_PER_FRAME = 4;   // max GL uploads per frame (avoids GPU stalls)
constexpr size_t MESH_UPLOAD_BYTES_PER_FRAME = 8u * 1024u * 1024u;
// GI work is bounded separately from world streaming and mesh uploads.
constexpr size_t GI_COARSE_VOXELS_PER_FRAME = 16u * 384u * 16u;
constexpr int GI_SOURCE_COPIES_PER_FRAME = 4;
constexpr int GI_REUSE_TILE_SIZE = 8; // keep neighboring fragment lanes coherent
constexpr float GI_REFLECTED_GAIN = 2.4f;
constexpr float GI_EMISSION_GAIN = 2.0f;
constexpr int   CHUNK_LOADS_PER_FRAME = 4;
constexpr int   CHUNK_UNLOADS_PER_FRAME = 2;
constexpr int   INITIAL_CHUNK_LOADS_PER_FRAME = 16;
constexpr int   LOADING_CHUNK_LOADS_PER_FRAME = 32;
constexpr int   CHUNK_GEN_TASKS_IN_FLIGHT_MAX = 8;
constexpr int   LOADING_CHUNK_GEN_TASKS_IN_FLIGHT_MAX = 12;
// Use the actual pool size (normally logical CPU count). Leave capacity for
// meshes/LOD and bound region scratch memory even on very large machines.
constexpr int chunkGenerationTasksInFlight(size_t workerCount, bool loading = false) {
    if (workerCount <= 1) return 1;
    const size_t spare = loading ? workerCount / 4 + (workerCount % 4 != 0 ? 1 : 0)
                                 : workerCount - workerCount / 2;
    const size_t tasks = workerCount - spare;
    const int cap = loading ? LOADING_CHUNK_GEN_TASKS_IN_FLIGHT_MAX
                            : CHUNK_GEN_TASKS_IN_FLIGHT_MAX;
    return tasks < static_cast<size_t>(cap) ? static_cast<int>(tasks) : cap;
}
constexpr int   CHUNK_MESH_TASKS_IN_FLIGHT = 2; // prevents mesh queue buildup
constexpr int   CHUNK_CACHE_READ_TASKS_IN_FLIGHT = 2;
constexpr int   CHUNK_CACHE_WRITE_TASKS_IN_FLIGHT = 1;
constexpr int   CHUNK_CACHE_IO_QUEUE_LIMIT = 64;
constexpr int   CHUNK_PREFETCH_AHEAD = 1;
constexpr int   CHUNK_WARM_CACHE_LIMIT = 64;
constexpr double STREAMING_MAIN_BUDGET_MS = 2.0;
constexpr double LOADING_MAIN_BUDGET_MS = 8.0;
constexpr int   LOADING_MESH_TASKS_IN_FLIGHT = 4;
constexpr int   LOADING_MESH_UPLOADS_PER_FRAME = 8;
constexpr size_t LOADING_MESH_UPLOAD_BYTES_PER_FRAME = 16u * 1024u * 1024u;

// Fluid updates are deliberately bounded independently from terrain and mesh
// work.  A large player-triggered waterfall may take several ticks to settle,
// but it must never monopolize a simulation frame or a catch-up loop.
constexpr size_t NEIGHBOR_BUDGET = 4096;
constexpr size_t BLOCK_TICK_BUDGET = 1024;
constexpr size_t LEAF_BUDGET = 2048;
constexpr size_t GRAVITY_BUDGET = 128;
constexpr size_t FLUID_UPDATES_PER_TICK = 256;
constexpr size_t FLUID_UPDATES_PER_FRAME = 512;
// Count limits remain the deterministic backstop; this small shared slice
// prevents a catch-up frame from spending all of its main-thread time on
// fluid work when individual updates become expensive.
constexpr double FLUID_MAIN_THREAD_BUDGET_MS = 1.5;
constexpr uint64_t FLUID_MESH_MERGE_TICKS = 2; // 100 ms at 20 game ticks/s

constexpr int   RENDER_DISTANCE_OPTIONS[] = {2, 4, 6, 8, 10, 12, 16};
constexpr int   RENDER_DISTANCE_OPTION_COUNT = 7;

// ── Visual environment ──────────────────────────────────────────────────
constexpr int   MSAA_SAMPLES = 4;
inline bool     SMOOTH_LIGHTING = true;
constexpr float NIGHT_AMBIENT_MIN = 0.20f;
constexpr float FOG_START_FRACTION = 0.65f;
constexpr int CLOUD_LOD_DISTANCE = 4096;
constexpr int CLOUD_LOD_MAX_CELL_SCALE = 8;

// ── Region Generation ────────────────────────────────────────────────────
// Chunks are generated in N×N "regions" to ensure perfect continuity
// across internal chunk boundaries. Padding extends the pre-computed
// column grid so all smoothing and river-flow operations
// have full neighbor data without cross-region queries.
constexpr int   REGION_SIZE_CHUNKS   = 3;     // N×N chunks per region (must be odd, >= 3)
constexpr int   REGION_PADDING       = 6;     // blocks of padding beyond region edge
                                              // covers: river_edge_extend(4) + biome_blend(2)
                                              //       + tree_leaf(3) + safety
constexpr int   REGION_SIZE_BLOCKS   = REGION_SIZE_CHUNKS * CHUNK_SIZE_X;        // 48
constexpr int   REGION_PADDED_SIZE   = REGION_SIZE_BLOCKS + 2 * REGION_PADDING;   // 60

// ── World Seed ─────────────────────────────────────────────────────────
inline uint64_t WORLD_SEED = 1234567890ULL;

// ── Terrain Generation ────────────────────────────────────────────────
constexpr int   SEA_LEVEL          = 63;
constexpr int   TERRAIN_MIN_HEIGHT = 4;
constexpr int   TERRAIN_MAX_HEIGHT = 303;

// Terrain/climate/router constants are versioned with WorldGenContext and
// intentionally live beside the algorithm in HeightPipeline.cpp. Changing
// them changes every seed and therefore requires a generation-version bump.

// ── Caves ─────────────────────────────────────────────────────────────
// Hybrid cave density fields, branching carvers, and aquifers.
constexpr int   BEDROCK_LEVEL              = -60;
constexpr int   CAVE_MIN_Y                 = BEDROCK_LEVEL + 2;
constexpr int   CAVE_TOP_MARGIN            = 10;
constexpr int   CAVE_DRY_ROOF              = 6;
constexpr int   CAVE_WET_ROOF              = 5;
constexpr float CAVE_CHEESE_SCALE_XZ       = 0.018f;
constexpr float CAVE_CHEESE_SCALE_Y        = 0.024f;
constexpr float CAVE_CHEESE_THRESHOLD      = 0.56f;
constexpr float CAVE_CHEESE_DEPTH_BONUS    = 0.16f;
constexpr float CAVE_SPAGHETTI_SCALE_XZ    = 0.028f;
constexpr float CAVE_SPAGHETTI_SCALE_Y     = 0.035f;
constexpr float CAVE_SPAGHETTI_THICKNESS   = 0.088f;
constexpr float CAVE_NOODLE_SCALE_XZ       = 0.055f;
constexpr float CAVE_NOODLE_SCALE_Y        = 0.075f;
constexpr float CAVE_NOODLE_THICKNESS      = 0.052f;
constexpr int   CAVE_CARVER_CELL_SIZE      = 64;
constexpr int   CAVE_CARVER_MAX_REACH      = 128;
constexpr float CAVE_CARVER_CHANCE         = 0.28f;
constexpr int   CAVE_LAVA_LEVEL            = -54;
constexpr int   CAVE_AQUIFER_LEVEL_BASE    = 30;
constexpr float CAVE_AQUIFER_THRESHOLD     = 0.02f;

// ── Snow ──────────────────────────────────────────────────────────────
constexpr int   SNOW_LINE_BASE           = 140;
constexpr float SNOW_TEMP_FACTOR         = 0.15f;
constexpr int   SNOW_LINE_DISABLED       = 999;

// ── Deepslate ─────────────────────────────────────────────────────────
constexpr int   DEEPSLATE_DEPTH          = 8;     // transition begins below this world Y

// Ore frequency and depth ranges are tuned directly in src/world/OreGenerator.cpp
// (they participate in the generation-versioned algorithm and are not runtime knobs).
// Tree placement probability is derived from the biome in src/world/TreeGenerator.cpp.

// ── Ice ───────────────────────────────────────────────────────────────
constexpr int   ICE_FREEZE_MAX_Y         = 80;

// ── Biome ─────────────────────────────────────────────────────────────
// ── Player ────────────────────────────────────────────────────────────
constexpr float PLAYER_SPEED      = 4.3f;
constexpr float SPRINT_SPEED      = 6.72f;
constexpr float CREATIVE_FLY_SPEED = 10.9f;
constexpr float CREATIVE_FLY_SPRINT_SPEED = 21.6f;
constexpr float CREATIVE_FLY_VERTICAL_SPEED = 7.5f;
constexpr float JUMP_SPEED        = 8.0f;
constexpr float GRAVITY           = 25.6f;
constexpr float PLAYER_HEIGHT     = 1.8f;
constexpr float PLAYER_WIDTH      = 0.6f;
constexpr float EYE_HEIGHT        = 1.62f;
constexpr float PLAYER_CROUCH_HEIGHT = 1.5f;
constexpr float PLAYER_CROUCH_EYE_HEIGHT = 1.27f;
constexpr float PLAYER_SWIM_HEIGHT = 0.6f;
constexpr float PLAYER_SWIM_EYE_HEIGHT = 0.4f;
constexpr float SNEAK_INPUT_FACTOR = 0.3f;
constexpr float MOUSE_SENSITIVITY = 0.15f;
constexpr float REACH_DISTANCE    = 6.0f;
constexpr float WATER_ACCELERATION_PER_TICK = 0.4f;
constexpr float WATER_CONTROL_ACCELERATION_PER_TICK = 0.8f;
constexpr float WATER_GRAVITY_PER_TICK = 0.4f;
constexpr float WATER_DRAG = 0.8f;
constexpr float WATER_SPRINT_DRAG = 0.9f;
constexpr float WATER_VERTICAL_DRAG = 0.8f;
constexpr float WATER_WALL_EXIT_SPEED = 6.0f;
constexpr float WATER_ENTRY_MAX_FALL_SPEED = 3.0f;
constexpr float PLAYER_HURT_IMMUNITY_SECONDS = 0.5f; // 10 ticks
inline bool     AUTO_JUMP         = true;

// Entity AI work budgets and behavior timing (runtime state, not world generation).
constexpr size_t AI_PATH_NODES_PER_FRAME = 512;
constexpr size_t AI_PATH_NODE_LIMIT = 4096;
constexpr size_t AI_SEARCH_SLICE_NODES = 32;
constexpr double AI_DIRECT_PATH_DISTANCE = 8.0;
constexpr size_t AI_ACTIVE_SEARCH_LIMIT = 8;
constexpr size_t AI_POI_BLOCKS_PER_FRAME = 8192;
constexpr double AI_PATH_RADIUS = 48.0;
constexpr double AI_NEAR_DISTANCE = 32.0;
constexpr float AI_NEAR_INTERVAL = 0.1f;
constexpr float AI_FAR_INTERVAL = 0.5f;
constexpr float AI_TARGET_MEMORY = 3.0f;
constexpr double AI_SIGHT_DISTANCE = 18.0;
constexpr double AI_VILLAGER_FEAR_DISTANCE = 8.0;
constexpr float AI_REPATH_INTERVAL = 0.5f;
constexpr float AI_STUCK_SECONDS = 0.6f;
constexpr float AI_RETRY_MIN_SECONDS = 2.0f;
constexpr float AI_RETRY_MAX_SECONDS = 8.0f;
constexpr float AI_PANIC_SECONDS = 3.0f;
constexpr double AI_SKELETON_MIN_DISTANCE = 6.0;
constexpr double AI_SKELETON_MAX_DISTANCE = 9.0;
constexpr double AI_STEP_HEIGHT = 0.5;
constexpr double AI_MAX_JUMP_HEIGHT = 1.0;
constexpr double AI_MAX_DROP = 2.0;
constexpr double AI_COLLISION_STEP = 0.15;
constexpr float AI_GRAVITY = 20.0f;
constexpr float AI_JUMP_SPEED = 8.0f;
constexpr float AI_ANIMAL_PANIC_SPEED = 1.8f;
constexpr float AI_VILLAGER_PANIC_SPEED = 1.6f;

// Village lifecycle uses simulated seconds; unloaded residents do not advance.
constexpr float VILLAGER_GROWTH_SECONDS = 1200.0f;
constexpr float VILLAGER_BREEDING_COOLDOWN = 300.0f;
constexpr float VILLAGE_DEFENSE_COOLDOWN = 600.0f;
constexpr size_t VILLAGE_ACTIONS_PER_SECOND = 8;
constexpr size_t VILLAGE_FARM_SCAN_SLICE = 64;
constexpr double VILLAGE_POI_RADIUS = 160.0;
constexpr size_t GENERATED_CROP_COLUMNS_PER_TICK = 128;

// ── UI ──────────────────────────────────────────────────────────────────
constexpr float UI_BUTTON_WIDTH      = 280.0f;
constexpr float UI_BUTTON_HEIGHT     = 44.0f;
constexpr float UI_BUTTON_SPACING    = 12.0f;
constexpr float UI_FONT_SCALE        = 1.8f;
constexpr float UI_TITLE_SCALE       = 4.5f;
constexpr float UI_OVERLAY_ALPHA     = 0.55f;
constexpr float UI_HOVER_SECONDS     = 0.12f;
constexpr float UI_FOCUS_SECONDS     = 0.10f;
constexpr float UI_PRESS_SECONDS     = 0.06f;
constexpr float UI_RELEASE_SECONDS   = 0.14f;
constexpr float UI_ACTIVATE_SECONDS  = 0.18f;

// Modern UI palette lives in src/ui/UIStyle.h (UiTheme); these constants
// remain as the shared, backend-neutral names other subsystems may reference.
namespace UIColors {
    constexpr glm::vec4 BACKGROUND(.09f,.114f,.137f,1);
    constexpr glm::vec4 OVERLAY(.025f,.04f,.05f,.64f);
    constexpr glm::vec4 BUTTON_NORMAL(.18f,.224f,.263f,1);
    constexpr glm::vec4 BUTTON_HOVER(.235f,.294f,.333f,1);
    constexpr glm::vec4 BUTTON_SELECTED(.20f,.32f,.29f,1);
    constexpr glm::vec3 TEXT_NORMAL(.929f,.949f,.961f);
    constexpr glm::vec3 TEXT_HOVER(.91f,1,.95f);
    constexpr glm::vec3 TEXT_TITLE(.929f,.949f,.961f);
}

// ── Hotbar ──────────────────────────────────────────────────────────────
constexpr int   HOTBAR_SLOTS        = 9;
constexpr float HOTBAR_SLOT_SIZE    = 48.0f;
constexpr float HOTBAR_GAP          = 4.0f;
constexpr float HOTBAR_PAD_X        = 8.0f;
constexpr float HOTBAR_PAD_Y        = 6.0f;
constexpr float HOTBAR_BAR_HEIGHT   = 58.0f;

// ── Creative Inventory ───────────────────────────────────────────────────
constexpr int   INV_COLS            = 5;
constexpr float INV_SLOT_SIZE       = 48.0f;
constexpr float INV_PADDING         = 8.0f;
constexpr float INV_LABEL_HEIGHT    = 16.0f;
constexpr float INV_TITLE_SCALE     = 2.5f;
constexpr float INV_INSTR_SCALE     = 1.2f;

// ── Colors ────────────────────────────────────────────────────────────
constexpr glm::vec4 SKY_COLOR(0.53f, 0.81f, 0.92f, 1.0f);

// ── Debug / Logging ─────────────────────────────────────────────────────
namespace LogConfig {
    constexpr bool FILE_OUTPUT = false; // also write log to the platform data directory
}

// ── Profiler ──────────────────────────────────────────────────────────
namespace ProfileConfig {
    constexpr int  FRAME_LOG_INTERVAL = 300;       // frames between periodic frame-time stats
    constexpr float SLOW_FRAME_THRESHOLD_MS = 33.0f; // warn if frame takes longer than this (~30 FPS)
}

} // namespace Config
