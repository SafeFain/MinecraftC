#pragma once

#include "world/ChunkStreamer.h"

class WorldStreaming {
    friend class WorldRuntime;
    ~WorldStreaming() = default;
    WorldStreaming(IChunkStreamingWorld& callbacks, ChunkStore& store, WorldGenerator& generator,
                   std::function<void(int)> prepare)
        : prepareWindow(std::move(prepare)), m_streamer(callbacks, store, generator) {}
    std::function<void(int)> prepareWindow;
    ChunkStreamer m_streamer;

public:
    void setRenderDistance(int distance) { m_streamer.setRenderDistance(distance); }
    int renderDistance() const { return m_streamer.renderDistance(); }
    void setLocalRenderEnabled(bool enabled) { m_streamer.setLocalRenderEnabled(enabled); }
    void setAdditionalStreamingInterests(std::vector<StreamingInterest> interests) {
        m_streamer.setAdditionalInterests(std::move(interests));
    }

    // Update chunk loading/unloading around player position
    void update(const glm::dvec3& playerPosition, int loadBudgetOverride = 0,
                const glm::dvec3& playerVelocity = glm::dvec3(0.0),
                int simulationDistance = -1) {
        prepareWindow(simulationDistance);
        m_streamer.update(playerPosition, loadBudgetOverride, playerVelocity, simulationDistance);
    }

    // ── Async generation pipeline ──────────────────────────────────────
    // Enqueue terrain generation. Groups ungenerated chunks into N×N regions
    // for perfect cross-chunk continuity. Remaining singletons use the old path.
    void enqueueGeneration(bool loading = false) { m_streamer.enqueueGeneration(loading); }

    // Check for newly-generated chunks and apply any pending cross-region
    // tree leaves that were waiting for those chunks to finish.
    void processCompletedGenerations(
        bool rebuildLightingNow = true,
        double mainThreadBudgetMs = Config::STREAMING_MAIN_BUDGET_MS) {
        m_streamer.processCompletedGenerations(rebuildLightingNow,
                                               mainThreadBudgetMs);
    }

    // Spin-wait for initial chunk generation (called once on first startGame)
    void waitForInitialGeneration(int maxWaitMs = 150) {
        m_streamer.waitForInitialGeneration(maxWaitMs);
    }

    using GenerationProgress = StreamingProgress;
    GenerationProgress generationProgress() const {
        return m_streamer.generationProgress();
    }
    GenerationProgress loadingProgress() const {
        return m_streamer.loadingProgress();
    }
    void persistGeneratedChunks() { m_streamer.persistGeneratedChunks(); }
    bool streamingTargetReady() const { return m_streamer.streamingTargetReady(); }
};
