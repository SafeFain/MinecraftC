#pragma once

#include "app/DimensionSimulation.h"
#include <functional>
#include <ranges>

class IGameRenderer;
class Player;
class ILandingView;
class WorldStreaming;
class ThreadPool;
struct WorldMetadata;

// Simulations have stable addresses until detach. Players borrow Worlds, and
// dimension I/O borrows the primary store for the lifetime of a loaded world.
class DimensionManager {
public:
    using Factory = std::function<std::unique_ptr<DimensionSimulation>(DimensionId)>;
    DimensionManager(ThreadPool& workers, Factory factory = {});
    DimensionSimulation& ensure(DimensionId, WorldMetadata&, SaveStore*, const std::filesystem::path& replicaRoot);
    void detach(Player&, const WorldMetadata&);
    void configureLod(const LodSettings&);
    const LodSettings& lod() const { return lodSettings; }
    void initializeModels(const std::filesystem::path& root, IGameRenderer&);

    DimensionSimulation* find(size_t id);
    const DimensionSimulation* find(size_t id) const;
    DimensionSimulation& at(DimensionId id);
    const DimensionSimulation& at(DimensionId id) const;

    // Preserve ascending dimension order without exposing the owning slots.
    auto ordered() {
        return std::views::iota(size_t{0}, simulations.size())
            | std::views::filter([this](size_t i) { return simulations[i] != nullptr; })
            | std::views::transform([this](size_t i) {
                return std::pair<DimensionId, DimensionSimulation&>{static_cast<DimensionId>(i), *simulations[i]};
            });
    }
    void forEach(auto&& visit) {
        for (auto [id, runtime] : ordered()) visit(id, runtime);
    }
    static std::optional<glm::dvec3> landing(const ILandingView&, WorldStreaming&, DimensionId, glm::ivec3 spawn,
        std::optional<glm::dvec3> preferred = {}, std::optional<glm::ivec3> bed = {});

private:
    ThreadPool& threadPool;
    Factory factory;
    LodSettings lodSettings;
    std::vector<std::unique_ptr<DimensionSimulation>> simulations;
    std::unique_ptr<DimensionSimulation> create(DimensionId);
};
