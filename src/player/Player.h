#include "game/StatusEffects.h"
#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <optional>
#include <functional>
#include <utility>
#include <map>

#include "world/Block.h"
#include "plugins/Runtime.h"
#include "game/GameRules.h"
#include "game/InventoryModel.h"
#include "game/SurvivalStats.h"
#include "game/Experience.h"
#include "game/HostSimulationState.h"
#include "game/EquipmentRules.h"
#include "core/Input.h"
#include "player/PlayerPhysics.h"
#include "player/PlayerVisual.h"
#include "entity/ProjectileLogic.h"
#include "game/CombatRules.h"

namespace Redstone {struct PistonSweep;}
class IPlayerWorld;
class EntityManager;
struct PotionDefinition;

class Player {
public:
    Player(IPlayerWorld& world);
    void bindWorld(IPlayerWorld& world, EntityManager* entities);
    MC_Event pluginEvent(MC_EventKind kind) const;
    const std::string& persistentIdentity() const {return m_persistentIdentity;}
    void setPersistentIdentity(std::string key) {m_persistentIdentity=std::move(key);}
    void followMount(const glm::dvec3& p) {setPosition(p);m_velocity=glm::vec3(0);m_onGround=false;m_fallDistance=0;}
    uint64_t roomPlayerId() const {return m_roomPlayerId;}
    void setRoomPlayerId(uint64_t id) { m_roomPlayerId = id; }
    void setOrientation(float yaw, float pitch);
    void captureSimulation(HostSimulationState& state) const;
    void restoreSimulation(const HostSimulationState& state);
    void setAuthority(bool enabled) { m_authority = enabled; cancelBowCharge(); m_mining = false; }
    void reconcileReplica(const glm::dvec3& position, const glm::vec3& velocity,
                          bool grounded, bool flying, PlayerPhysics::Pose pose, bool initial);

    // ── Input ───────────────────────────────────────────────────────
    void handleMouseDelta(float dx, float dy, float sensitivity, bool invertY);
    void handleMovement(const InputState& input, float dt);
    bool tryUseInteractiveBlock();
    void handleMouseButton(int button, ButtonAction action);

    // ── Update ──────────────────────────────────────────────────────
    void update(float dt);
    void pushPiston(const Redstone::PistonSweep&);

    // ── State ───────────────────────────────────────────────────────
    glm::dvec3 getEyePosition() const;
    glm::dvec3 getPosition() const { return m_position; }
    void setPosition(const glm::dvec3& pos) {
        m_position = pos;
        m_visualPositionInitialized = false;
        m_visualHorizontalVelocity = glm::vec2(0.0f);
        m_landingSpeed = 0.0f;
    }
    void teleport(const glm::dvec3& pos);
    glm::vec3 getForward() const   { return m_forward; }
    float getYaw() const   { return m_yaw; }
    float getPitch() const { return m_pitch; }
    glm::vec3 velocity() const { return m_velocity; }

    std::optional<glm::ivec3> getHighlightedBlock() const { return m_highlightedBlock; }
    void setReplicaMining(float progress, std::optional<glm::ivec3> target) {
        if (!m_authority) { m_replicaMiningProgress = progress; m_replicaMiningTarget = target; }
    }
    float getMiningProgress() const {
        if (!m_authority) return m_highlightedBlock && m_highlightedBlock == m_replicaMiningTarget ? m_replicaMiningProgress : 0;
        if (!m_mining || !m_miningTarget || m_miningRequired <= 0.0f) return 0.0f;
        return std::min(m_miningProgress / m_miningRequired, 1.0f);
    }

    bool isMouseLocked() const { return m_mouseLocked; }
    void setMouseLocked(bool locked) {
        if (m_mouseLocked && !locked) {
            m_velocity.x = m_velocity.z = 0;
            if (m_flying) m_velocity.y = 0;
            m_isSprinting = false;
        }
        m_mouseLocked = locked;
        if (!locked) { cancelBowCharge(); m_mining = false; m_miningTarget.reset(); m_miningProgress = 0; }
    }
    void toggleMouseLock() { setMouseLocked(!m_mouseLocked); }

    bool isFlying() const { return m_flying; }
    bool isSurvival() const { return m_gameMode == GameMode::Survival; }
    bool isSpectator() const { return m_gameMode == GameMode::Spectator; }
    void configureRules(GameMode mode, Difficulty difficulty);
    void setEntityManager(EntityManager* entities) { m_entities = entities; }
    void setBedCallback(std::function<void(const glm::ivec3&)> callback) {
        m_bedCallback = std::move(callback);
    }
    void setBlockBreakCallback(
        std::function<void(const glm::ivec3&, BlockId)> callback) {
        m_blockBreakCallback = std::move(callback);
    }
    void setDamageCallback(std::function<void(float)> callback) {
        m_damageCallback = std::move(callback);
    }
    void setCombatCallback(std::function<void(const CombatFeedback&)> callback) {
        m_combatCallback = std::move(callback);
    }
    void setDefenseCallback(std::function<void(const DamageOutcome&)> callback) {
        m_defenseCallback = std::move(callback);
    }
    GameMode gameMode() const { return m_gameMode; }
    Difficulty difficulty() const { return m_difficulty; }
    InventoryModel& inventory() { return m_inventory; }
    const InventoryModel& inventory() const { return m_inventory; }
    SurvivalStats& survivalStats() { return m_survivalStats; }
    const SurvivalStats& survivalStats() const { return m_survivalStats; }
    Experience& experience() { return m_experience; }
    const Experience& experience() const { return m_experience; }
    void collectExperience(uint32_t points) {
        points = EquipmentRules::repairWithExperience(m_inventory, static_cast<size_t>(m_selectedSlot), points, m_equipmentRandom);
        const auto before = m_experience.level();
        m_experience.addPoints(static_cast<int32_t>(std::min<uint32_t>(points, INT32_MAX)));
        ++m_experiencePickups;
        if (m_experience.level()/5 > before/5) ++m_experienceLevelSounds;
    }
    uint32_t enchantmentSeed = 1;
    uint64_t m_equipmentRandom = 0x6a09e667f3bcc909ULL;
    uint64_t experiencePickups() const { return m_experiencePickups; }
    uint64_t experienceLevelSounds() const { return m_experienceLevelSounds; }
    DamageOutcome takeDamage(float amount, bool bypassArmor = false);
    DamageOutcome takeDamage(const DamageSourceInfo& source);
    void ignite(float seconds) { if(!m_effects.level(StatusEffectType::FireResistance)){ unsigned protection = 0; for (const auto& armor : m_inventory.armor()) protection += armor.enchantment(EnchantmentId::FireProtection); m_burningSeconds = std::max(m_burningSeconds, seconds * std::max(0.f,1.f-.15f*protection)); } }
    StatusEffects& statusEffects() {return m_effects;}
    const StatusEffects& statusEffects() const {return m_effects;}
    void applyPotion(const PotionDefinition&,float intensity=1.f);
    void extinguish() { m_burningSeconds = 0.0f; m_burnDamageTicks = 0; }
    void setRainExposure(bool exposed) { m_rainExposed = exposed; }
    void resetDamageImmunity() { m_hurtImmunity = {}; }
    void setSelectedSlot(int slot) {
        if (slot < 0 || slot >= 9) return;
        if (slot != m_selectedSlot) {
            cancelBowCharge();
            m_attackTicks = 0.0f;
        }
        m_selectedSlot = slot;
    }
    void animateItemUse() { startSwing(); }
    int selectedSlot() const { return m_selectedSlot; }
    float airFraction() const { return std::clamp(m_airTicks / 300.0f, 0.0f, 1.0f); }
    bool underwater() const { return m_airTicks < 300; }
    bool onGround() const { return m_onGround; }
    bool isSprinting() const { return m_isSprinting; }
    PlayerPhysics::Pose pose() const { return m_pose; }
    bool isSneaking() const { return m_pose == PlayerPhysics::Pose::Crouching; }
    bool isSwimming() const { return m_pose == PlayerPhysics::Pose::Swimming; }
    bool isCrawling() const { return m_pose == PlayerPhysics::Pose::Crawling; }
    float currentHeight() const { return PlayerPhysics::dimensions(m_pose).height; }
    void setToggleSneak(bool enabled) {
        if (m_toggleSneak != enabled) m_sneakLatched = false;
        m_toggleSneak = enabled;
    }
    float landingSpeed() const { return m_landingSpeed; }
    void applyImpulse(const glm::vec3& impulse) { m_velocity += impulse; }
    bool bowCharging() const { return m_bowCharging; }
    float bowCharge() const {
        return m_bowCharging ? bowChargeStrength(m_bowChargeSeconds) : 0.0f;
    }
    std::optional<ProjectileLaunch> bowLaunchPreview() const;
    float attackStrength() const;
    bool hasChargedAttackTarget() const;
    void cancelBowCharge() { m_bowCharging = false; m_bowChargeSeconds = 0.0f; }
    void setSleepingVisual(bool sleeping, float progress = 1.0f) {
        m_sleeping = sleeping;
        m_sleepProgress = std::clamp(progress, 0.0f, 1.0f);
        if (sleeping) {
            // A sleep transition owns the player interaction state.  Clear
            // held actions here as well as in the input router so a button
            // that was held when the bed was clicked cannot resume mining or
            // shielding after the wake animation.
            m_velocity = glm::vec3(0.0f);
            m_onGround = true;
            m_isSprinting = false;
            m_swimming = false;
            m_sneakLatched = false;
            m_sneakInput = false;
            m_pose = PlayerPhysics::Pose::Standing;
            m_eyeHeight = Config::EYE_HEIGHT;
            m_mining = false;
            m_miningTarget.reset();
            m_miningProgress = 0.0f;
            m_miningRequired = 0.0f;
            m_blocking = false;
            m_actionCooldown = 0.0f;
            m_swingProgress = 1.0f;
            cancelBowCharge();
        }
    }

    bool sneakInput() const {return m_sneakInput;}
    float actionUseCooldown() const {return m_actionCooldown;}
    void setActionUseCooldown(float seconds){m_actionCooldown=std::max(m_actionCooldown,seconds);}
    ItemStack activeItem() const;
    float pluginCooldown(const std::string& key) const {const auto it=m_pluginCooldowns.find(key);return it==m_pluginCooldowns.end()?0:it->second;}
    void completePluginAction(const std::string& key,float cooldown,uint32_t wear){if(m_gameMode==GameMode::Survival&&wear){auto& s=m_inventory.slot(static_cast<size_t>(m_selectedSlot));EquipmentRules::damage(s,wear,m_equipmentRandom);}m_pluginCooldowns[key]=cooldown;startSwing();}
    const std::map<std::string,float>& pluginCooldowns() const {return m_pluginCooldowns;}
    void setPluginCooldowns(std::map<std::string,float> values){m_pluginCooldowns=std::move(values);}
    void clearPluginCooldowns(){m_pluginCooldowns.clear();}
    std::optional<glm::dvec3> pluginTarget() const;
    PlayerVisualState visualState() const;
    void applyReplicaVisualState(const PlayerVisualState& state);

private:
    bool m_authority = true;
    IPlayerWorld* m_world;
    std::function<void(const glm::ivec3&, BlockId)> m_blockBreakCallback;
    std::function<void(float)> m_damageCallback;
    std::function<void(const CombatFeedback&)> m_combatCallback;
    std::function<void(const DamageOutcome&)> m_defenseCallback;

    // Position & velocity
    glm::dvec3 m_position{0.0, 50.0, 0.0};
    glm::vec3 m_velocity{0.0f, 0.0f, 0.0f};
    glm::dvec3 m_previousVisualPosition{0.0};
    glm::vec2 m_visualHorizontalVelocity{0.0f};
    bool m_visualPositionInitialized = false;
    float m_landingSpeed = 0.0f;

    // View angles
    uint64_t m_roomPlayerId = 0;
    std::string m_persistentIdentity="local";
    float m_yaw = 0.0f;
    float m_pitch = 0.0f;
    float m_eyeHeight = Config::EYE_HEIGHT;

    // Direction vectors
    glm::vec3 m_forward{0.0f, 0.0f, 1.0f};
    glm::vec3 m_right{1.0f, 0.0f, 0.0f};

    // State
    bool m_onGround = false;
    bool m_isSprinting = false;
    bool m_mouseLocked = true;
    bool m_flying = false;
    PlayerPhysics::Pose m_pose = PlayerPhysics::Pose::Standing;
    bool m_swimming = false;
    bool m_sneakLatched = false;
    bool m_toggleSneak = false;
    bool m_sneakInput = false;
    bool m_spaceWasDown = false;
    float m_lastSpaceReleaseTime = 1.0f;  // time since last SPACE release (for double-tap detection)

    // Interaction
    std::optional<glm::ivec3> m_highlightedBlock;
    float m_actionCooldown = 0.0f;
    GameMode m_gameMode = GameMode::Creative;
    Difficulty m_difficulty = Difficulty::Normal;
    InventoryModel m_inventory;
    SurvivalStats m_survivalStats;
    Experience m_experience;
    uint64_t m_experiencePickups=0, m_experienceLevelSounds=0;
    EntityManager* m_entities = nullptr;
    std::function<void(const glm::ivec3&)> m_bedCallback;
    int m_selectedSlot = 0;
    bool m_mining = false;
    std::optional<glm::ivec3> m_miningTarget;
    float m_miningProgress = 0.0f;
    float m_miningRequired = 0.0f;
    float m_survivalTickRemainder = 0.0f;
    float m_fallDistance = 0.0f;
    int m_airTicks = 300;
    uint32_t m_environmentDamageTicks = 0;
    StatusEffects m_effects;
    float m_effectRemainder=0;
    void tickStatusEffects(float);
    float m_burningSeconds = 0.0f;
    uint32_t m_burnDamageTicks = 0;
    bool m_rainExposed = false;
    bool m_blocking = false;
    float m_shieldUseTicks = 0.0f;
    float m_attackTicks = 100.0f;
    uint32_t m_swingSequence = 0;
    float m_replicaMiningProgress = 0;
    std::optional<glm::ivec3> m_replicaMiningTarget;
    float m_swingProgress = 1.0f;
    float m_miningSwingSeconds = 0.0f;
    bool m_bowCharging = false;
    float m_bowChargeSeconds = 0.0f;
    bool m_sleeping = false;
    float m_sleepProgress = 0.0f;
    PlayerPhysics::HurtImmunity m_hurtImmunity;

    // ── Internal methods ─────────────────────────────────────────────
    void updateDirectionVectors();
    void updateSleeping(float dt);
    void moveAndCollide(const glm::vec3& delta);
    void moveFlyingAndCollide(const glm::vec3& delta);
    bool checkCollision(double px, double py, double pz) const;
    bool checkCollision(double px, double py, double pz, float height) const;
    float findGround() const;
    bool isInWater() const;
    bool isEyeInWater() const;
    bool isFeetInWater() const;
    bool pointInWater(double x, double y, double z) const;
    void updatePose();
    bool canStandAtOffset(double dx, double dz, double drop) const;
    void applyPhysics(float dt);
    void updateHighlight();
    void updateMining(float dt);
    void updateEnvironment(uint32_t ticks);

    bool breakBlock();
    bool breakBlockImpl();
    bool placeBlockImpl();
    DamageOutcome takeDamageImpl(const DamageSourceInfo&);
    bool placeBlock();
    bool pluginClimbing() const;
    std::map<std::string,float> m_pluginCooldowns;
    uint32_t m_pluginDamageTicks=0;
    bool m_pluginClimbUp=false;
    void beginBowCharge();
    void releaseBow();
    void startSwing();
    bool collidesWithPlayer(const glm::ivec3& blockPos,
                            BlockId block = BlockId::STONE) const;
};
