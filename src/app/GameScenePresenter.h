#pragma once
#include <optional>

#include "core/RuntimeClock.h"
#include "player/PlayerRenderer.h"
#include "player/PlayerVisual.h"
#include "renderer/Camera.h"
#include "renderer/CameraEffects.h"
#include "renderer/HeldItemRenderer.h"
#include "renderer/ParticleSystem.h"
#include "renderer/VisualQuality.h"

#include <filesystem>
#include <vector>
#include <map>

class Chunk;
struct ClientSettings;
class GameSession;
class IGameRenderer;
class Localization;
class Player;
class Window;
class IBlockView;
enum class GameState;

class GameScenePresenter {
public:
    struct VisibleChunk {
        const Chunk* chunk = nullptr;
        glm::mat4 model{1.0f};
        float distance2 = 0.0f;
    };

    GameScenePresenter();

    void initialize(IGameRenderer& renderer,
                    const std::filesystem::path& assetRoot);
    void resetGraphics();
    void restoreGraphics(IGameRenderer& renderer,
                         const std::filesystem::path& assetRoot);
    void resetForWorld(const glm::dvec3& playerPosition);
    void resetPlayerFeedback(const glm::dvec3& playerPosition);
    void updateCamera(const IBlockView& world, const Player& player,
                      float dt, bool playerDead,
                      bool sleeping = false,
                      const glm::ivec3& sleepBed = glm::ivec3(0),
                      const glm::vec3& sleepFacing = glm::vec3(0.0f, 0.0f, -1.0f),
                      float sleepProgress = 0.0f, glm::dvec3 interpolation = {},
                      std::optional<glm::vec2> angles = {});
    void render(const GameSession& session, IGameRenderer& renderer,
                const ClientSettings& settings, Window& window,
                const Localization& localization, GameState state,
                bool showFirstPersonItem, float dt,
                RuntimeClock::Tick now);
    void onPlayerDamaged(float amount);
    void cyclePerspective();

    Camera camera;
    CameraEffects cameraEffects;
    VisualExposure visualExposure;
    CameraPerspective perspective = CameraPerspective::FirstPerson;
    glm::dvec3 cameraWorldPosition{0.0};
    EntityModelRegistry playerModels;
    PlayerRenderer playerRenderer;
    HeldItemRenderer heldItemRenderer;
    std::vector<VisibleChunk> visibleChunks;
    std::vector<ParticleRenderData> particleRenderData;
    float titleUpdateSeconds = 0.0f;

private:
    struct SkinResource;
    std::map<uint64_t,std::shared_ptr<SkinResource>> skins;
    model::ModelHandle skinRigs[2]{};
    void prepareSkins(const GameSession&,IGameRenderer&);
    struct RemotePlayer {
        PlayerRenderer model;
        glm::dvec3 position{0};
        float yaw = 0, pitch = 0;
        HeldItemUseState use;
    };
    std::map<uint64_t, RemotePlayer> remotePlayerModels;
    struct MotionPresentation {uint8_t age=0;float elapsed=0;};
    std::map<uint64_t,MotionPresentation> pistonPresentation;
    void appendBowTrajectory(const GameSession& session,
                             const glm::dvec3& renderOrigin);
};
