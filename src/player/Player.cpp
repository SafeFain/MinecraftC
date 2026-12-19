#include "game/NetherProgression.h"
#include "game/DimensionRules.h"
#include "plugins/Runtime.h"
#include "world/BiomeBlockLogic.h"
#include "player/Player.h"
#include "world/NetherPortal.h"
#include "world/World.h"
#include "world/RedstoneBlocks.h"
#include "world/Block.h"
#include "player/PlayerPhysics.h"
#include "Config.h"
#include "game/SurvivalRules.h"
#include "entity/EntityManager.h"

#include <cmath>
#include <algorithm>
#include <utility>

Player::Player(World& world) : m_world(&world) {}

void Player::bindWorld(World& world, EntityManager* entities) {
    cancelBowCharge();
    handleMouseButton(MouseButton::Left, ButtonAction::Release);
    handleMouseButton(MouseButton::Right, ButtonAction::Release);
    cancelBowCharge();
    m_mining = false;
    m_miningTarget.reset();
    m_miningProgress = 0;
    m_blocking = false;
    m_shieldUseTicks = 0;
    m_world = &world;
    m_entities = entities;
    m_highlightedBlock.reset();
    teleport(m_position);
}

void Player::teleport(const glm::dvec3& pos) {
    cancelBowCharge();
    m_position = pos;
    m_velocity = glm::vec3(0.0f);
    m_visualPositionInitialized = false;
    m_visualHorizontalVelocity = glm::vec2(0.0f);
    m_landingSpeed = 0.0f;
    m_onGround = false;
    m_fallDistance = 0.0f;
    m_swimming = false;
    m_pose = PlayerPhysics::Pose::Standing;
    m_eyeHeight = Config::EYE_HEIGHT;
}

void Player::configureRules(GameMode mode, Difficulty difficulty) {
    cancelBowCharge();
    m_gameMode = mode;
    m_difficulty = difficulty;
    m_blocking = false;
    m_shieldUseTicks = 0.0f;
    m_mining = false;
    m_miningTarget.reset();
    m_miningProgress = 0.0f;
    m_swimming = false;
    m_sneakLatched = false;
    m_sneakInput = false;
    m_pose = PlayerPhysics::Pose::Standing;
    m_eyeHeight = Config::EYE_HEIGHT;
    resetDamageImmunity();
    if (mode == GameMode::Spectator) {
        m_flying = true;
        m_onGround = false;
        m_velocity = glm::vec3(0.0f);
    } else {
        m_flying = false;
        m_velocity.y = 0.0f;
    }
}

MC_Event Player::pluginEvent(MC_EventKind kind) const {
    auto e=Plugins::event(kind);e.player_id=m_roomPlayerId;e.dimension=static_cast<uint32_t>(m_world->dimension());
    if(!m_authority)e.role=MC_CLIENT;
    for(int i=0;i<3;++i)e.player[i]=m_position[i];
    return e;
}
DamageOutcome Player::takeDamage(float amount, bool bypassArmor) {
    DamageSourceInfo source;
    source.amount = amount;
    source.armorApplies = !bypassArmor;
    source.causesExhaustion = !bypassArmor;
    return takeDamage(source);
}

DamageOutcome Player::takeDamage(const DamageSourceInfo& source) {
    if (!m_authority) return {};
    auto e=pluginEvent(MC_DAMAGE_PRE);e.damage=source.amount;
    if(!Plugins::dispatch(e))return {};
    auto adjusted=source;adjusted.amount=e.damage;
    auto result=takeDamageImpl(adjusted);
    if(result.appliedDamage>0) {e.kind=MC_DAMAGE_POST;e.damage=result.appliedDamage;Plugins::dispatch(e);}
    return result;
}

DamageOutcome Player::takeDamageImpl(const DamageSourceInfo& source) {
    if(source.cause==DamageCause::Fire&&m_effects.level(StatusEffectType::FireResistance))return {};
    DamageOutcome outcome;
    outcome.rawDamage = source.amount;
    const auto& rules = m_world->gameRules();
    if ((source.cause == DamageCause::Fall && !rules.boolean(GameRuleId::FallDamage)) ||
        (source.cause == DamageCause::Drowning && !rules.boolean(GameRuleId::DrowningDamage)) ||
        (source.cause == DamageCause::Fire && !rules.boolean(GameRuleId::FireDamage)))
        return outcome;
    if (m_gameMode != GameMode::Survival || source.amount <= 0.0f)
        return outcome;

    if (source.shieldBlockable && source.hasOrigin && m_blocking &&
        m_shieldUseTicks >= 5.0f &&
        m_inventory.offhand().id == ItemId::SHIELD &&
        CombatRules::sourceInFront(m_position, m_forward, source.origin)) {
        outcome.blocked = true;
        auto& shield = m_inventory.offhand();
        const uint16_t wear = CombatRules::shieldDurabilityDamage(source.amount);
        if (EquipmentRules::damage(shield, wear, m_equipmentRandom)) {
            m_blocking = false;
            m_shieldUseTicks = 0.0f;
            outcome.shieldBroken = true;
        }
        if (m_defenseCallback) m_defenseCallback(outcome);
        return outcome;
    }

    float reduced = source.amount;
    if (source.armorApplies) {
        const float armor = static_cast<float>(totalArmorPoints(m_inventory));
        float toughness = 0.0f;
        for (const auto& stack : m_inventory.armor()) {
            if (!stack.empty() && stack.id >= ItemId::DIAMOND_HELMET &&
                stack.id <= ItemId::DIAMOND_BOOTS)
                toughness += 2.0f;
            if(!stack.empty()&&stack.id>=ItemId::NETHERITE_HELMET&&stack.id<=ItemId::NETHERITE_BOOTS)toughness+=3.f;
        }
        reduced = CombatRules::armorDamage(reduced, armor, toughness);
    }
    if (source.cause != DamageCause::Void && source.cause != DamageCause::Starvation) {
        const auto specific = source.cause == DamageCause::Fire ? EnchantmentId::FireProtection :
            source.cause == DamageCause::Explosion ? EnchantmentId::BlastProtection :
            source.cause == DamageCause::Projectile ? EnchantmentId::ProjectileProtection :
            source.cause == DamageCause::Fall ? EnchantmentId::FeatherFalling : EnchantmentId::Protection;
        reduced *= 1.f - .04f * EquipmentRules::protection(m_inventory, specific, true, specific == EnchantmentId::FeatherFalling ? 3 : 2);
    }
    const float accepted = PlayerPhysics::damageAfterImmunity(
        m_hurtImmunity, reduced, Config::PLAYER_HURT_IMMUNITY_SECONDS);
    if (accepted <= 0.0f) return outcome;

    if (source.armorApplies) {
        const uint16_t wear = CombatRules::armorDurabilityDamage(source.amount);
        for (auto& armor : m_inventory.armor()) {
            if (armor.empty()) continue;
            const uint16_t maximum = getItemProps(armor.id).maxDurability;
            if (maximum == 0) continue;
            EquipmentRules::damage(armor, wear, m_equipmentRandom);
        }
    }
    outcome.appliedDamage = accepted;
    if (source.retaliate && source.cause != DamageCause::Thorns) {
        for (auto& armor : m_inventory.armor()) {
            const auto level = armor.enchantment(EnchantmentId::Thorns);
            if (level && EquipmentRules::random(m_equipmentRandom) % 100 < 15u * level) {
                source.retaliate(1.f + EquipmentRules::random(m_equipmentRandom) % 4);
                EquipmentRules::damage(armor,2,m_equipmentRandom);
            }
        }
    }
    m_survivalStats.damage(accepted);
    if (source.causesExhaustion && m_authority) m_survivalStats.addExhaustion(0.1f);
    float resistance=0;
    for(const auto& stack:m_inventory.armor())if(!stack.empty()&&stack.id>=ItemId::NETHERITE_HELMET&&stack.id<=ItemId::NETHERITE_BOOTS)resistance+=.1f;
    unsigned blastProtection = 0; if (source.cause == DamageCause::Explosion) for (const auto& armor : m_inventory.armor()) blastProtection += armor.enchantment(EnchantmentId::BlastProtection);
    m_velocity += source.impulse*(1.f-resistance)*std::max(0.f,1.f-.15f*blastProtection);
    if (m_damageCallback) m_damageCallback(accepted);
    return outcome;
}

// ── Input ─────────────────────────────────────────────────────────────

void Player::reconcileReplica(const glm::dvec3& position, const glm::vec3& velocity,
                               bool grounded, bool flying, PlayerPhysics::Pose pose, bool initial) {
    if (initial || glm::distance(m_position, position) > 3) teleport(position);
    else m_position += (position - m_position) * .4;
    m_velocity = velocity;
    m_onGround = grounded; m_flying = flying; m_pose = pose;
}

void Player::captureSimulation(HostSimulationState& s) const {
    s.equipmentRandom=m_equipmentRandom;
    s.velocity=m_velocity;
    s.yaw=m_yaw;
    s.pitch=m_pitch;
    s.fallDistance=m_fallDistance;
    s.air=m_airTicks;
    s.environmentTicks=m_environmentDamageTicks;
    s.burnTicks=m_burnDamageTicks;
    s.burning=m_burningSeconds;
    s.attackTicks=m_attackTicks;
    s.immunity=m_hurtImmunity.remaining;
    s.lastDamage=m_hurtImmunity.lastDamage;
    s.survivalRemainder=m_survivalTickRemainder;
    s.effectRemainder=m_effectRemainder;
    s.actionCooldown=m_actionCooldown;
    s.slot=static_cast<uint8_t>(m_selectedSlot);
    s.grounded=m_onGround;
    s.flying=m_flying;
}

void Player::restoreSimulation(const HostSimulationState& s) {
    m_equipmentRandom=s.equipmentRandom;
    m_velocity=s.velocity;
    m_yaw=s.yaw;
    m_pitch=s.pitch;
    updateDirectionVectors();
    m_fallDistance=s.fallDistance;
    m_airTicks=s.air;
    m_environmentDamageTicks=s.environmentTicks;
    m_burnDamageTicks=s.burnTicks;
    m_burningSeconds=s.burning;
    m_attackTicks=s.attackTicks;
    m_hurtImmunity={s.immunity,s.lastDamage};
    m_survivalTickRemainder=s.survivalRemainder;
    m_effectRemainder=s.effectRemainder;
    m_actionCooldown=s.actionCooldown;
    m_selectedSlot=s.slot;
    m_onGround=s.grounded!=0;
    m_flying=isSpectator() || (!isSurvival() && s.flying);
}

void Player::setOrientation(float yaw, float pitch) {
    if (!std::isfinite(yaw) || !std::isfinite(pitch)) return;
    m_yaw = std::remainder(yaw, 360.0f);
    m_pitch = std::clamp(pitch, -89.9f, 89.9f);
    updateDirectionVectors();
}

void Player::handleMouseDelta(float dx, float dy, float sensitivity, bool invertY) {
    if (!m_mouseLocked) return;

    m_yaw   -= dx * sensitivity;
    m_pitch += dy * sensitivity * (invertY ? 1.0f : -1.0f);
    m_pitch = std::max(-89.9f, std::min(89.9f, m_pitch));
}

void Player::handleMovement(const InputState& input, float dt) {
    if (!m_mouseLocked) return;

    if (m_toggleSneak && input.pressed(InputAction::Sneak))
        m_sneakLatched = !m_sneakLatched;
    m_sneakInput = m_toggleSneak ? m_sneakLatched
                                 : input.held(InputAction::Sneak);

    if(m_entities && m_entities->riding(m_roomPlayerId)){m_velocity=glm::vec3(0);m_fallDistance=0;m_onGround=false;return;}

    // ── Double-tap SPACE to toggle flight ──────────────────────────
    bool spaceDown = input.held(InputAction::Jump);
    m_pluginClimbUp=spaceDown;

    if (spaceDown && !m_spaceWasDown) {
        // Space just pressed — check for double-tap
        if (m_gameMode == GameMode::Creative &&
            m_lastSpaceReleaseTime > 0.0f && m_lastSpaceReleaseTime < 0.35f) {
            m_flying = !m_flying;
            m_velocity.y = 0.0f;
            m_lastSpaceReleaseTime = 1.0f;  // prevent chain double-taps
        }
    }

    // Track time since last release (not held duration)
    if (!spaceDown) {
        m_lastSpaceReleaseTime += dt;
    } else {
        m_lastSpaceReleaseTime = 0.0f;
    }

    m_spaceWasDown = spaceDown;

    m_isSprinting = input.held(InputAction::Sprint) &&
        input.value(InputAction::MoveForward) > 0.00001f;
    if (m_gameMode == GameMode::Survival && !m_survivalStats.canSprint())
        m_isSprinting = false;
    const bool touchingWater = m_gameMode != GameMode::Spectator && isInWater();
    const bool eyeInWater = isEyeInWater();
    if (m_flying) m_swimming = false;
    else if (m_swimming)
        m_swimming = m_isSprinting && touchingWater;
    else
        m_swimming = m_isSprinting && touchingWater && eyeInWater && isFeetInWater();
    if (m_sneakInput && !eyeInWater) m_isSprinting = false;
    updatePose();

    float speed = m_isSprinting ? Config::SPRINT_SPEED : Config::PLAYER_SPEED;
    const auto below=m_world->getBlock(static_cast<int>(std::floor(m_position.x)),static_cast<int>(std::floor(m_position.y-.1)),static_cast<int>(std::floor(m_position.z)));
    const auto soul = m_inventory.armor()[3].enchantment(EnchantmentId::SoulSpeed);
    if ((below == BlockId::SOUL_SAND || below == BlockId::SOUL_SOIL) && soul) speed *= 1.405f + .105f * (soul - 1);
    else if(below==BlockId::SOUL_SAND)speed*=.4f;
    speed *= std::max(0.f,1.f-.15f*m_effects.level(StatusEffectType::Slowness));
    const bool inWater = touchingWater && !m_flying;

    const bool movingSlowly = m_pose == PlayerPhysics::Pose::Crouching ||
                              m_pose == PlayerPhysics::Pose::Crawling;
    glm::vec2 shaped = PlayerPhysics::javaMovementInput({
        input.value(InputAction::MoveLeft) - input.value(InputAction::MoveRight),
        input.value(InputAction::MoveForward) - input.value(InputAction::MoveBackward)},
        movingSlowly);
    if (movingSlowly) shaped *= (Config::SNEAK_INPUT_FACTOR + .15f * m_inventory.armor()[2].enchantment(EnchantmentId::SwiftSneak)) / Config::SNEAK_INPUT_FACTOR;
    glm::vec3 moveDir(0.0f);
    glm::vec3 planarForward(m_forward.x, 0.0f, m_forward.z);
    if (glm::length(planarForward) > 0.0f)
        planarForward = glm::normalize(planarForward);
    moveDir += planarForward * shaped.y;
    moveDir += m_right * shaped.x;

    if (m_flying) {
        // Creative flight uses camera yaw for horizontal travel. Vertical
        // controls are independent, so Space+Shift holds altitude.
        glm::vec3 horizontal(moveDir.x, 0.0f, moveDir.z);
        const float horizontalLength = glm::length(horizontal);
        if (horizontalLength > 1.0f) horizontal /= horizontalLength;
        const float flySpeed = m_isSprinting
            ? Config::CREATIVE_FLY_SPRINT_SPEED
            : Config::CREATIVE_FLY_SPEED;
        float vertical = 0.0f;
        if (input.held(InputAction::Jump)) vertical += 1.0f;
        if (m_sneakInput)
            vertical -= 1.0f;
        const glm::vec3 flightDelta =
            horizontal * flySpeed * dt +
            glm::vec3(0.0f, vertical * Config::CREATIVE_FLY_VERTICAL_SPEED * dt,
                      0.0f);
        if (m_gameMode == GameMode::Spectator)
            m_position += flightDelta;
        else
            moveFlyingAndCollide(flightDelta);
        m_velocity.y = 0.0f;
    } else {
        // Java-style water travel keeps momentum and applies its drag once per
        // 20 Hz game tick. Fractional tick exponents keep the result stable at
        // different render frame rates.
        glm::vec3 horizontal(moveDir.x, 0.0f, moveDir.z);
        float hLen = glm::length(horizontal);
        if (inWater) {
            if (hLen > 1.0f) horizontal /= hLen;
            const float ticks = std::max(0.0f, dt * 20.0f);
            const float depth = std::min(3.f, float(m_inventory.armor()[3].enchantment(EnchantmentId::DepthStrider))) * (m_onGround ? 1.f : .5f) / 3.f;
            const float waterAcceleration = Config::WATER_ACCELERATION_PER_TICK + (.1f - Config::WATER_ACCELERATION_PER_TICK) * depth;
            m_velocity.x += horizontal.x * waterAcceleration * ticks;
            m_velocity.z += horizontal.z * waterAcceleration * ticks;
            if (m_swimming) {
                const float convergence = m_forward.y < -0.2f ? 0.085f : 0.06f;
                const float blend = 1.0f - std::pow(1.0f - convergence, ticks);
                m_velocity.y += (m_forward.y * 20.0f - m_velocity.y) * blend;
            }
            if (input.held(InputAction::Jump))
                m_velocity.y += Config::WATER_CONTROL_ACCELERATION_PER_TICK * ticks;
            if (m_sneakInput)
                m_velocity.y -= Config::WATER_CONTROL_ACCELERATION_PER_TICK * ticks;
            const float drag = std::pow(m_isSprinting
                ? Config::WATER_SPRINT_DRAG : Config::WATER_DRAG + (.54600006f - Config::WATER_DRAG) * depth, ticks);
            m_velocity.x *= drag;
            m_velocity.z *= drag;
            m_velocity.y *= std::pow(Config::WATER_VERTICAL_DRAG, ticks);
            const glm::dvec2 before(m_position.x, m_position.z);
            const glm::vec2 requested(m_velocity.x * dt, m_velocity.z * dt);
            moveAndCollide(glm::vec3(requested.x, 0.0f, requested.y));
            const glm::dvec2 actual(m_position.x - before.x,
                                    m_position.z - before.y);
            const bool horizontalCollision =
                glm::length(glm::vec2(actual) - requested) > 0.001f;
            if (horizontalCollision &&
                !checkCollision(m_position.x, m_position.y + 0.6,
                                m_position.z))
                m_velocity.y = Config::WATER_WALL_EXIT_SPEED;
            if (m_gameMode == GameMode::Survival) {
                const float moved = static_cast<float>(glm::distance(
                    before, glm::dvec2(m_position.x, m_position.z)));
                if (m_authority) m_survivalStats.addExhaustion(moved * 0.01f);
            }
        } else if (hLen > 0.0f) {
            m_velocity.x = m_velocity.z = 0.0f;
            if (hLen > 1.0f) { horizontal /= hLen; hLen = 1.0f; }
            horizontal *= speed * dt;
            if (m_sneakInput && m_onGround) {
                const glm::vec2 backed = PlayerPhysics::backOffFromEdge(
                    glm::vec2(horizontal.x, horizontal.z), 0.6f,
                    [this](float x, float z, float drop) {
                        return canStandAtOffset(x, z, drop);
                    });
                horizontal.x = backed.x;
                horizontal.z = backed.y;
            }
            const glm::dvec2 before(m_position.x, m_position.z);
            moveAndCollide(horizontal);
            if (m_gameMode == GameMode::Survival) {
                const float moved = static_cast<float>(glm::distance(
                    before, glm::dvec2(m_position.x, m_position.z)));
                const float rate = m_isSprinting ? 0.1f : 0.0f;
                if (m_authority) m_survivalStats.addExhaustion(moved * rate);
            }
        } else if (!inWater) {
            m_velocity.x = m_velocity.z = 0.0f;
        }

        // Liquid controls were integrated above. Vertical collision and
        // gravity are applied once during update(), after input routing.
        if (inWater) {
            m_onGround = false;
            m_fallDistance = 0.0f;
        } else if (input.held(InputAction::Jump) && m_onGround) {
            m_velocity.y = Config::JUMP_SPEED;
            m_onGround = false;
            if (m_gameMode == GameMode::Survival)
                if (m_authority) m_survivalStats.addExhaustion(m_isSprinting ? 0.2f : 0.05f);
        }
    }
}

void Player::handleMouseButton(int button, ButtonAction action) {
    if (!m_authority) return;
    if (!m_mouseLocked) return;
    if (m_gameMode == GameMode::Spectator) return;
    if (button==MouseButton::Right && action==ButtonAction::Press && tryUseInteractiveBlock()) return;
    const ItemStack& selected =
        m_inventory.slot(static_cast<size_t>(m_selectedSlot));
    if (button == MouseButton::Right && action == ButtonAction::Press) {
        const auto* behavior=Plugins::itemBehavior(selected.id);
        if(behavior&&!behavior->action.empty()&&Plugins::content().extensions.actions.at(behavior->action).contextual()) {
            if(m_actionCooldown<=0.0f)(void)placeBlockImpl();
            return;
        }
    }
    if (button == MouseButton::Right && selected.id == ItemId::BOW) {
        if (action == ButtonAction::Press) beginBowCharge();
        else if (action == ButtonAction::Release) releaseBow();
        return;
    }
    if (button == MouseButton::Right && m_gameMode == GameMode::Survival &&
        m_inventory.offhand().id == ItemId::SHIELD) {
        m_blocking = action != ButtonAction::Release;
        if (!m_blocking) m_shieldUseTicks = 0.0f;
        if (m_blocking) return;
    }

    if (button == MouseButton::Left) {
        if (action == ButtonAction::Release) {
            m_mining = false;
            m_miningTarget.reset();
            m_miningProgress = 0.0f;
            m_miningRequired = 0.0f;
            return;
        }
        if (action != ButtonAction::Press) return;

        startSwing();
        m_miningSwingSeconds = 0.0f;
        const auto& stack = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
        const auto& properties = getItemProps(stack.id);
        const float speed = properties.attackSpeed > 0.0f
            ? properties.attackSpeed : CombatRules::DEFAULT_ATTACK_SPEED;
        const float baseDamage = std::max(0.f,(properties.attackDamage > 0.0f
            ? properties.attackDamage : CombatRules::DEFAULT_ATTACK_DAMAGE)+
            3.f*m_effects.level(StatusEffectType::Strength)-4.f*m_effects.level(StatusEffectType::Weakness));
        const float strength = CombatRules::attackStrength(m_attackTicks, speed);
        const bool strong = CombatRules::strongAttack(strength);
        const bool critical = CombatRules::criticalAttack(
            strong, m_fallDistance > 0.0f && m_velocity.y < 0.0f,
            m_onGround, isInWater(), m_isSprinting);
        const bool sweeping = CombatRules::sweepingAttack(
            properties.tool == ToolKind::Sword, strong, m_onGround,
            m_isSprinting, critical);
        float damage = CombatRules::scaledAttackDamage(baseDamage, strength);
        if (critical) damage *= 1.5f;
        MeleeAttackResult result;
        if (m_entities) {
            result = m_entities->attackRay(
                getEyePosition(), m_forward,
                {m_gameMode == GameMode::Survival ? 3.0f : Config::REACH_DISTANCE,
                 damage, critical, sweeping, strong && m_isSprinting, stack, strength}, m_roomPlayerId,m_persistentIdentity);
        }
        if (result.foundTarget) {
            m_attackTicks = 0.0f;
            m_mining = false;
            if (result.primaryDamaged && m_gameMode == GameMode::Survival) {
                if (m_authority) m_survivalStats.addExhaustion(0.1f);
                const bool combatTool = properties.tool == ToolKind::Sword ||
                    properties.tool == ToolKind::Axe ||
                    properties.tool == ToolKind::Pickaxe ||
                    properties.tool == ToolKind::Shovel ||
                    properties.tool == ToolKind::Hoe;
                if (combatTool && properties.maxDurability > 0) {
                    auto& mutableStack = m_inventory.slot(
                        static_cast<size_t>(m_selectedSlot));
                    const uint16_t wear = properties.tool == ToolKind::Sword ? 1 : 2;
                    EquipmentRules::damage(mutableStack, wear, m_equipmentRandom);
                }
            }
            if (m_combatCallback) {
                AttackKind kind = result.primaryDamaged
                    ? (critical ? AttackKind::Critical
                       : sweeping ? AttackKind::Sweep
                       : strong ? AttackKind::Strong : AttackKind::Weak)
                    : AttackKind::Miss;
                m_combatCallback({kind, result.primaryDamage,
                                  result.primaryPosition,
                                  result.sweptPositions});
            }
            return;
        }

        const auto blockHit = m_world->raycast(
            getEyePosition(), m_forward, Config::REACH_DISTANCE);
        if (!blockHit) {
            m_attackTicks = 0.0f;
            m_mining = false;
            if (m_combatCallback)
                m_combatCallback({AttackKind::Miss, 0.0f, {}, {}});
        } else if (m_gameMode == GameMode::Creative) {
            breakBlock();
            m_actionCooldown = std::max(m_actionCooldown,0.15f);
        } else {
            m_mining = true;
        }
    } else if (button == MouseButton::Right && action == ButtonAction::Press &&
               m_actionCooldown <= 0.0f) {
        if (placeBlock()) {
            startSwing();
            m_actionCooldown = std::max(m_actionCooldown,0.15f);
        }
    }
}

// ── Update ────────────────────────────────────────────────────────────

void Player::updateSleeping(float dt) {
    tickStatusEffects(dt);
    // Bed animation freezes movement and interaction, but survival and
    // environmental simulation still advance so fire, drowning, hunger and
    // hurt immunity can cancel the sleep just like normal gameplay.
    m_visualHorizontalVelocity = glm::vec2(0.0f);
    m_landingSpeed = 0.0f;
    PlayerPhysics::tickHurtImmunity(m_hurtImmunity, dt);
    m_attackTicks += dt * 20.0f;
    if (!m_authority || m_gameMode != GameMode::Survival) return;
    m_survivalTickRemainder += dt * 20.0f;
    const uint32_t ticks = static_cast<uint32_t>(m_survivalTickRemainder);
    if (ticks == 0) return;
    m_survivalStats.tick(m_difficulty, ticks, m_world->gameRules().boolean(GameRuleId::NaturalHealthRegeneration));
    updateEnvironment(ticks);
    m_survivalTickRemainder -= static_cast<float>(ticks);
}

void Player::update(float dt) {
    if(m_authority && m_gameMode!=GameMode::Spectator)m_world->touchRedstoneOre({int(std::floor(m_position.x)),int(std::floor(m_position.y-.01)),int(std::floor(m_position.z))});
    for(auto it=m_pluginCooldowns.begin();it!=m_pluginCooldowns.end();){it->second=std::max(0.0f,it->second-dt);if(it->second==0)it=m_pluginCooldowns.erase(it);else ++it;}
    if (m_sleeping) {
        updateSleeping(dt);
        return;
    }
    tickStatusEffects(dt);
    if (m_visualPositionInitialized && dt > 0.00001f) {
        m_visualHorizontalVelocity = PlayerPhysics::horizontalVelocity(
            m_previousVisualPosition, m_position, dt);
    } else {
        m_visualHorizontalVelocity = glm::vec2(0.0f);
        m_visualPositionInitialized = true;
    }
    m_previousVisualPosition = m_position;
    m_landingSpeed = 0.0f;
    PlayerPhysics::tickHurtImmunity(m_hurtImmunity, dt);
    m_attackTicks += dt * 20.0f;
    if (m_blocking) m_shieldUseTicks += dt * 20.0f;
    if (m_actionCooldown > 0.0f) {
        m_actionCooldown -= dt;
    }
    if (m_swingProgress < 1.0f)
        m_swingProgress = std::min(1.0f, m_swingProgress + dt / 0.32f);
    if (m_bowCharging) {
        const ItemStack& selected =
            m_inventory.slot(static_cast<size_t>(m_selectedSlot));
        if (selected.id != ItemId::BOW ||
            (m_gameMode == GameMode::Survival &&
             m_inventory.count(ItemId::ARROW) == 0)) {
            cancelBowCharge();
        } else {
            m_bowChargeSeconds = std::min(
                BOW_FULL_CHARGE_SECONDS, m_bowChargeSeconds + dt);
        }
    }

    updateDirectionVectors();
    if(!m_entities || !m_entities->riding(m_roomPlayerId))applyPhysics(dt);
    else {m_velocity=glm::vec3(0);m_fallDistance=0;m_onGround=false;}
    m_eyeHeight = PlayerPhysics::approachEyeHeight(
        m_eyeHeight, PlayerPhysics::dimensions(m_pose).eyeHeight, dt);
    updateHighlight();
    if (m_authority) updateMining(dt);
    if (m_authority && m_gameMode == GameMode::Survival) {
        m_survivalTickRemainder += dt * 20.0f;
        const uint32_t ticks = static_cast<uint32_t>(m_survivalTickRemainder);
        if (ticks > 0) {
            m_survivalStats.tick(m_difficulty, ticks, m_world->gameRules().boolean(GameRuleId::NaturalHealthRegeneration));
            updateEnvironment(ticks);
            m_survivalTickRemainder -= static_cast<float>(ticks);
        }
    }
}

ItemStack Player::activeItem() const {
    if (m_gameMode == GameMode::Spectator) return {};
    return m_inventory.slot(static_cast<size_t>(m_selectedSlot));
}

std::optional<ProjectileLaunch> Player::bowLaunchPreview() const {
    if (!m_bowCharging || !m_entities || activeItem().id != ItemId::BOW)
        return std::nullopt;
    const float strength = bowCharge();
    const glm::vec3 inherited(
        m_visualHorizontalVelocity.x, m_velocity.y,
        m_visualHorizontalVelocity.y);
    return ProjectileLaunch{
        getEyePosition() + glm::dvec3(m_forward) * 0.45,
        projectileLaunchVelocity(
            m_forward, bowLaunchSpeed(strength), inherited),
        bowLaunchDamage(strength) * (activeItem().enchantment(EnchantmentId::Power) ? 1.25f + .25f * activeItem().enchantment(EnchantmentId::Power) : 1.f)};
}

void Player::beginBowCharge() {
    if (m_actionCooldown > 0.0f || !m_entities) return;
    if (m_gameMode == GameMode::Survival &&
        m_inventory.count(ItemId::ARROW) == 0) return;
    m_blocking = false;
    m_bowCharging = true;
    m_bowChargeSeconds = 0.0f;
}

void Player::releaseBow() {
    const auto launch = bowLaunchPreview();
    cancelBowCharge();
    if (!launch) return;
    const bool infinite = activeItem().enchantment(EnchantmentId::Infinity) != 0;
    if (m_gameMode == GameMode::Survival && !infinite &&
        !m_inventory.remove(ItemId::ARROW, 1)) return;

    m_entities->spawnArrow(
        launch->origin, launch->velocity, launch->damage, true, m_roomPlayerId, activeItem(), m_gameMode == GameMode::Survival && !infinite, m_persistentIdentity.empty() ? "local" : m_persistentIdentity);
    if (m_gameMode == GameMode::Survival) {
        auto& bow = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
        EquipmentRules::damage(bow, 1, m_equipmentRandom);
    }
    startSwing();
    m_actionCooldown = 0.15f;
}

PlayerVisualState Player::visualState() const {
    return {{m_visualHorizontalVelocity.x, m_velocity.y,
             m_visualHorizontalVelocity.y}, m_onGround, m_isSprinting,
            m_swingSequence, m_swingProgress, m_sleeping, m_sleepProgress,
            attackStrength(), m_pose, bowCharging(), bowCharge(),
            m_blocking && !m_inventory.offhand().empty() &&
                m_inventory.offhand().id == ItemId::SHIELD};
}

float Player::attackStrength() const {
    const ItemStack& stack = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
    const float speed = getItemProps(stack.id).attackSpeed > 0.0f
        ? getItemProps(stack.id).attackSpeed
        : CombatRules::DEFAULT_ATTACK_SPEED;
    return CombatRules::attackStrength(m_attackTicks, speed);
}

bool Player::hasChargedAttackTarget() const {
    if (!m_entities || attackStrength() < 1.0f) return false;
    return m_entities->hasAttackTarget(
        getEyePosition(), m_forward,
        m_gameMode == GameMode::Survival ? 3.0f : Config::REACH_DISTANCE);
}

void Player::startSwing() {
    ++m_swingSequence;
    m_swingProgress = 0.0f;
}

void Player::updateDirectionVectors() {
    float yawRad   = glm::radians(m_yaw);
    float pitchRad = glm::radians(m_pitch);

    m_forward = glm::vec3(
        std::cos(pitchRad) * std::sin(yawRad),
        std::sin(pitchRad),
        std::cos(pitchRad) * std::cos(yawRad)
    );
    m_forward = glm::normalize(m_forward);

    glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
    m_right = glm::normalize(glm::cross(worldUp, m_forward));
}

glm::dvec3 Player::getEyePosition() const {
    return m_position + glm::dvec3(0.0, m_eyeHeight, 0.0);
}

// ── Movement & Collision ──────────────────────────────────────────────

void Player::moveAndCollide(const glm::vec3& delta) {
    bool blockedX = false, blockedZ = false;
    double blockedTargetX = m_position.x;
    double blockedTargetZ = m_position.z;
    const int steps = PlayerPhysics::movementSubsteps(glm::length(delta));
    const glm::vec3 step = delta / static_cast<float>(steps);

    // Bound each collision query so a slow frame cannot carry the player
    // across a one-block wall or into a corner.
    for (int i = 0; i < steps; ++i) {
        bool steppedThisSubstep = false;
        const double newX = m_position.x + step.x;
        if (!checkCollision(newX, m_position.y, m_position.z)) {
            m_position.x = newX;
        } else if (m_onGround &&
                   !checkCollision(newX, m_position.y + 0.5, m_position.z)) {
            m_position.y += 0.5;
            m_position.x = newX;
            steppedThisSubstep = true;
        } else {
            blockedX = true;
            blockedTargetX = newX;
        }

        const double newZ = m_position.z + step.z;
        if (!checkCollision(m_position.x, m_position.y, newZ)) {
            m_position.z = newZ;
        } else if (m_onGround && !steppedThisSubstep &&
                   !checkCollision(m_position.x, m_position.y + 0.5, newZ)) {
            m_position.y += 0.5;
            m_position.z = newZ;
        } else {
            blockedZ = true;
            blockedTargetZ = newZ;
        }
    }

    // Auto jump uses the normal vertical impulse. It never teleports the
    // player onto the obstacle, so the arc follows the same physics as Space.
    const bool movementBlocked = blockedX || blockedZ;
    const double raisedY = m_position.y + 1.0;
    const bool currentHeadroomClear =
        !checkCollision(m_position.x, raisedY, m_position.z);
    const bool targetHeadroomClear =
        (!blockedX || !checkCollision(blockedTargetX, raisedY, m_position.z)) &&
        (!blockedZ || !checkCollision(m_position.x, raisedY, blockedTargetZ));
    if (PlayerPhysics::shouldAutoJump(
            Config::AUTO_JUMP && !m_sneakInput, m_onGround, movementBlocked,
            currentHeadroomClear, targetHeadroomClear)) {
        m_velocity.y = Config::JUMP_SPEED;
        m_onGround = false;
        if (m_gameMode == GameMode::Survival)
            if (m_authority) m_survivalStats.addExhaustion(m_isSprinting ? 0.2f : 0.05f);
    }
}

void Player::moveFlyingAndCollide(const glm::vec3& delta) {
    // Substeps prevent high-speed sprint flight from tunneling through a
    // one-block wall during a slow frame.
    constexpr float maxStep = 0.20f;
    const int steps = std::max(
        1, static_cast<int>(std::ceil(glm::length(delta) / maxStep)));
    const glm::vec3 step = delta / static_cast<float>(steps);
    for (int i = 0; i < steps && m_flying; ++i) {
        const double nextX = m_position.x + step.x;
        if (!checkCollision(nextX, m_position.y, m_position.z))
            m_position.x = nextX;

        const double nextZ = m_position.z + step.z;
        if (!checkCollision(m_position.x, m_position.y, nextZ))
            m_position.z = nextZ;

        const double nextY = m_position.y + step.y;
        if (!checkCollision(m_position.x, nextY, m_position.z)) {
            m_position.y = nextY;
            m_onGround = false;
        } else if (step.y < 0.0f) {
            m_position.y = findGround() + 0.001f;
            m_onGround = true;
            m_flying = false;
            m_fallDistance = 0.0f;
        }
    }
}

bool Player::checkCollision(double px, double py, double pz) const {
    return checkCollision(px, py, pz, PlayerPhysics::dimensions(m_pose).height);
}

bool Player::checkCollision(double px, double py, double pz, float height) const {
    const double halfW = Config::PLAYER_WIDTH / 2.0;
    const double margin = 0.001;

    int minX = static_cast<int>(std::floor(px - halfW + margin));
    int maxX = static_cast<int>(std::floor(px + halfW - margin));
    int minY = static_cast<int>(std::floor(py - margin));
    int maxY = static_cast<int>(std::floor(py + height - margin));
    int minZ = static_cast<int>(std::floor(pz - halfW + margin));
    int maxZ = static_cast<int>(std::floor(pz + halfW - margin));

    for (int bx = minX; bx <= maxX; ++bx) {
        for (int by = minY; by <= maxY; ++by) {
            for (int bz = minZ; bz <= maxZ; ++bz) {
                // Includes moving piston shapes at authoritative tick progress.
                for(const auto& box:m_world->collisionBoxesAt({bx,by,bz})) {
                    if (px - halfW < bx + box.max.x &&
                        px + halfW > bx + box.min.x &&
                        py < by + box.max.y &&
                        py + height > by + box.min.y &&
                        pz - halfW < bz + box.max.z &&
                        pz + halfW > bz + box.min.z) return true;
                }
            }
        }
    }
    return false;
}

float Player::findGround() const {
    return PlayerPhysics::findSupportHeight(
        m_position.x, m_position.y, m_position.z,
        [this](int x, int y, int z) { return m_world->getBlock(x, y, z); });
}

bool Player::isInWater() const {
    const double half = Config::PLAYER_WIDTH * 0.5 - 0.001;
    const int minX = static_cast<int>(std::floor(m_position.x - half));
    const int maxX = static_cast<int>(std::floor(m_position.x + half));
    const int minZ = static_cast<int>(std::floor(m_position.z - half));
    const int maxZ = static_cast<int>(std::floor(m_position.z + half));
    const float height = PlayerPhysics::dimensions(m_pose).height;
    const int minY = static_cast<int>(std::floor(m_position.y));
    const int maxY = static_cast<int>(std::floor(m_position.y + height));
    for (int x = minX; x <= maxX; ++x)
        for (int z = minZ; z <= maxZ; ++z)
            for (int y = minY; y <= maxY; ++y) {
                const BlockId block = m_world->getBlock(x, y, z);
                if (isWater(block) && m_position.y < y + fluidSurfaceHeight(block) &&
                    m_position.y + height > y) return true;
            }
    return false;
}

bool Player::pointInWater(double x, double y, double z) const {
    const int bx = static_cast<int>(std::floor(x));
    const int by = static_cast<int>(std::floor(y));
    const int bz = static_cast<int>(std::floor(z));
    const BlockId block = m_world->getBlock(bx, by, bz);
    return isWater(block) && y < by + fluidSurfaceHeight(block);
}

bool Player::isEyeInWater() const {
    const glm::dvec3 eye = getEyePosition();
    return pointInWater(eye.x, eye.y, eye.z);
}

bool Player::isFeetInWater() const {
    return pointInWater(m_position.x, m_position.y + 0.01,
                        m_position.z);
}

void Player::updatePose() {
    PlayerPhysics::Pose desired = PlayerPhysics::Pose::Standing;
    if (m_swimming) desired = PlayerPhysics::Pose::Swimming;
    else if (m_sneakInput && !m_flying) desired = PlayerPhysics::Pose::Crouching;
    if (m_gameMode == GameMode::Spectator) {
        m_pose = desired;
        return;
    }
    const auto fits = [this](PlayerPhysics::Pose pose) {
        return !checkCollision(m_position.x, m_position.y, m_position.z,
                               PlayerPhysics::dimensions(pose).height);
    };
    const bool desiredFits = fits(desired);
    m_pose = PlayerPhysics::resolvePose(desired, desiredFits,
        desiredFits || fits(PlayerPhysics::Pose::Crouching));
}

bool Player::canStandAtOffset(double dx, double dz, double drop) const {
    return checkCollision(m_position.x + dx, m_position.y - drop,
                          m_position.z + dz,
                          PlayerPhysics::dimensions(m_pose).height);
}

void Player::applyPhysics(float dt) {
    if (m_flying) return; // no physics in flight mode

    const bool inWater = m_gameMode != GameMode::Spectator && isInWater();
    float dy = 0.0f;
    if(pluginClimbing()) {
        m_fallDistance=0;m_velocity.y=m_pluginClimbUp?2.5f:m_sneakInput?0.0f:std::max(m_velocity.y,-2.0f);dy=m_velocity.y*dt;
    } else if (inWater) {
        m_fallDistance = 0.0f;
        if (!m_swimming)
            m_velocity.y -= Config::WATER_GRAVITY_PER_TICK *
                            std::max(0.0f, dt * 20.0f);
        m_velocity.y = std::max(m_velocity.y, -Config::WATER_ENTRY_MAX_FALL_SPEED);
        dy = m_velocity.y * dt;
    } else {
        const PlayerPhysics::VerticalMotion motion =
            PlayerPhysics::integrateGravity(m_velocity.y, Config::GRAVITY, dt);
        m_velocity.y = motion.velocity;
        dy = motion.displacement;
    }

    // Vertical movement is swept in bounded steps. In particular, a ceiling
    // hit retains the last non-colliding position; deriving a ceiling from the
    // old player height could push the AABB down into the floor.
    const int steps = PlayerPhysics::movementSubsteps(dy);
    const float stepY = dy / static_cast<float>(steps);
    bool verticalBlocked = false;
    for (int i = 0; i < steps; ++i) {
        const double newY = m_position.y + stepY;
        if (!checkCollision(m_position.x, newY, m_position.z)) {
            m_position.y = newY;
            m_onGround = false;
            if (stepY < 0.0f) m_fallDistance += -stepY;
            continue;
        }

        verticalBlocked = true;
        if (stepY < 0.0f) {
            m_landingSpeed = std::max(m_landingSpeed, -m_velocity.y);
            m_position.y = findGround() + 0.001f;
            m_onGround = true;
            if (m_gameMode == GameMode::Survival && m_fallDistance > 3.0f) {
                DamageSourceInfo source;
                source.amount = std::floor(m_fallDistance - 3.0f);
                source.cause = DamageCause::Fall;
                source.armorApplies = false;
                source.causesExhaustion = false;
                takeDamage(source);
            }
            m_fallDistance = 0.0f;
        }
        break;
    }
    if (verticalBlocked) m_velocity.y = 0.0f;

    // Clamp Y
    if (m_position.y < static_cast<double>(Config::WORLD_MIN_Y)) {
        if (m_world->dimension()==DimensionId::Overworld) {
            m_position.y = static_cast<double>(Config::WORLD_MIN_Y) + 0.01;
            m_velocity.y = 0.0f;
            m_onGround = true;
        }
    }
    const float height = PlayerPhysics::dimensions(m_pose).height;
    if (m_position.y > Config::WORLD_MAX_Y - height) {
        m_position.y = Config::WORLD_MAX_Y - height;
    }
}

void Player::updateEnvironment(uint32_t ticks) {
    if(static_cast<uint32_t>(m_world->dimension())>=2&&m_position.y<Config::WORLD_MIN_Y-2&&Plugins::dimensionContent(m_world->dimension()).voidTarget.empty()) {
        m_environmentDamageTicks+=ticks;
        if(m_environmentDamageTicks>=10){DamageSourceInfo source;source.amount=4;source.cause=DamageCause::Generic;source.armorApplies=false;source.causesExhaustion=false;takeDamage(source);m_environmentDamageTicks=0;}
        return;
    }
    const glm::ivec3 eye(
        static_cast<int>(std::floor(getEyePosition().x)),
        static_cast<int>(std::floor(getEyePosition().y)),
        static_cast<int>(std::floor(getEyePosition().z)));
    const glm::ivec3 feet(
        static_cast<int>(std::floor(m_position.x)),
        static_cast<int>(std::floor(m_position.y)),
        static_cast<int>(std::floor(m_position.z)));
    const auto frost = m_inventory.armor()[3].enchantment(EnchantmentId::FrostWalker);
    if (frost && m_onGround) {
        const int radius = 2 + frost;
        const int y = int(std::floor(m_position.y - .01));
        for (int z = feet.z-radius; z <= feet.z+radius; ++z) for (int x = feet.x-radius; x <= feet.x+radius; ++x) {
            const double dx = x+.5-m_position.x, dz = z+.5-m_position.z;
            if (dx*dx+dz*dz > radius*radius) continue;
            if (m_world->getLoadedBlock(x,y,z) == BlockId::WATER && m_world->getLoadedBlock(x,y+1,z) == BlockId::AIR && !collidesWithPlayer({x,y,z},BlockId::FROSTED_ICE)) {
                m_world->setBlock(x,y,z,BlockId::FROSTED_ICE);
                m_world->scheduleResource({x,y,z},BlockId::WATER,60+EquipmentRules::random(m_equipmentRandom)%61);
            }
        }
    }
    const auto soul = m_inventory.armor()[3].enchantment(EnchantmentId::SoulSpeed);
    const auto standing = m_world->getLoadedBlock(feet.x,feet.y-1,feet.z);
    if (soul && m_onGround && standing && (*standing == BlockId::SOUL_SAND || *standing == BlockId::SOUL_SOIL) && glm::length(m_visualHorizontalVelocity) > .01f && EquipmentRules::random(m_equipmentRandom)%100 < 4)
        EquipmentRules::damage(m_inventory.armor()[3],1,m_equipmentRandom);
    const BlockId eyeBlock = m_world->getBlock(eye.x, eye.y, eye.z);
    const BlockId feetBlock = m_world->getBlock(feet.x, feet.y, feet.z);
    float contact=0;
    if(feetBlock==BlockId::SOUL_FIRE || eyeBlock==BlockId::SOUL_FIRE)contact=2;
    const double half=Config::PLAYER_WIDTH/2.0;
    for(int z=int(std::floor(m_position.z-half));z<=int(std::floor(m_position.z+half));++z)for(int x=int(std::floor(m_position.x-half));x<=int(std::floor(m_position.x+half));++x)for(int y=feet.y;y<=int(std::floor(m_position.y+PlayerPhysics::dimensions(m_pose).height));++y)if(const auto* b=Plugins::blockBehavior(m_world->getBlock(x,y,z)))contact=std::max(contact,b->damage);
    if(contact>0){m_pluginDamageTicks+=ticks;if(m_pluginDamageTicks>=10){DamageSourceInfo source;source.amount=contact;source.cause=(feetBlock==BlockId::SOUL_FIRE||eyeBlock==BlockId::SOUL_FIRE)?DamageCause::Fire:DamageCause::Generic;takeDamage(source);m_pluginDamageTicks%=10;}}else m_pluginDamageTicks=0;
    if (feetBlock == BlockId::FIRE || eyeBlock == BlockId::FIRE || feetBlock==BlockId::SOUL_FIRE || eyeBlock==BlockId::SOUL_FIRE)
        ignite(4.0f);
    if (isWater(feetBlock) || isWater(eyeBlock) || m_rainExposed) {
        m_burningSeconds = 0.0f;
        m_burnDamageTicks = 0;
    } else if (m_burningSeconds > 0.0f) {
        m_burningSeconds = std::max(0.0f, m_burningSeconds - ticks / 20.0f);
        m_burnDamageTicks += ticks;
        while (m_burnDamageTicks >= 20) {
            DamageSourceInfo source;
            source.amount = 4.0f;
            source.cause = DamageCause::Fire;
            takeDamage(source);
            m_burnDamageTicks -= 20;
        }
    }
    if (isWater(eyeBlock)) {
        const auto respiration = m_inventory.armor()[0].enchantment(EnchantmentId::Respiration);
        for (int i = 0; i < static_cast<int>(ticks); ++i)
            if (!respiration || EquipmentRules::random(m_equipmentRandom) % (respiration + 1) == 0) --m_airTicks;
        if (m_airTicks <= 0) {
            m_environmentDamageTicks += ticks;
            if (m_environmentDamageTicks >= 20) {
                DamageSourceInfo source;
                source.amount = 2.0f;
                source.cause = DamageCause::Drowning;
                source.armorApplies = false;
                source.causesExhaustion = false;
                takeDamage(source);
                m_environmentDamageTicks = 0;
            }
        }
    } else {
        m_airTicks = std::min(300, m_airTicks + static_cast<int>(ticks) * 4);
    }
    if (isLava(feetBlock) || isLava(eyeBlock)) {
        m_environmentDamageTicks += ticks;
        if (m_environmentDamageTicks >= 10) {
            DamageSourceInfo source;
            source.amount = 4.0f;
            source.cause = DamageCause::Fire;
            takeDamage(source);
            m_environmentDamageTicks = 0;
        }
    } else if (pointInsideBlockCollision(eyeBlock,
                   glm::vec3(getEyePosition()-glm::dvec3(eye)))) {
        m_environmentDamageTicks += ticks;
        if (m_environmentDamageTicks >= 10) {
            DamageSourceInfo source;
            source.amount = 1.0f;
            source.cause = DamageCause::Generic;
            source.armorApplies = false;
            source.causesExhaustion = false;
            takeDamage(source);
            m_environmentDamageTicks = 0;
        }
    }
}

// ── Block interaction ─────────────────────────────────────────────────

void Player::updateHighlight() {
    if (m_gameMode == GameMode::Spectator) {
        m_highlightedBlock.reset();
        return;
    }
    auto hit = m_world->raycast(getEyePosition(), m_forward, Config::REACH_DISTANCE);
    if (hit) {
        m_highlightedBlock = hit->blockPos;
    } else {
        m_highlightedBlock = std::nullopt;
    }
}

bool Player::breakBlock() {
    if(m_world->redstoneTickPending())return false;
    const auto hit=m_world->raycast(getEyePosition(),m_forward,Config::REACH_DISTANCE);
    if(!hit || m_world->pistonReserved(hit->blockPos))return false;
    auto e=pluginEvent(MC_BREAK_PRE);e.x=hit->blockPos.x;e.y=hit->blockPos.y;e.z=hit->blockPos.z;
    e.block=static_cast<uint16_t>(m_world->getBlock(e.x,e.y,e.z));e.item=static_cast<uint16_t>(activeItem().id);
    if(!Plugins::dispatch(e))return false;
    if(!breakBlockImpl())return false;
    e.kind=MC_BREAK_POST;e.cancelled=0;Plugins::dispatch(e);return true;
}

bool Player::breakBlockImpl() {
    auto hit = m_world->raycast(getEyePosition(), m_forward, Config::REACH_DISTANCE);
    if (hit) {
        glm::ivec3 breakPos = hit->blockPos;
        BlockId block = m_world->getBlock(
            hit->blockPos.x, hit->blockPos.y, hit->blockPos.z);
        if (block == BlockId::SUNFLOWER_TOP &&
            m_world->getBlock(breakPos.x, breakPos.y - 1, breakPos.z) ==
                BlockId::SUNFLOWER_BOTTOM) {
            --breakPos.y;
            block = BlockId::SUNFLOWER_BOTTOM;
        }
        if (m_gameMode == GameMode::Survival) {
            const bool blockDrops = m_world->gameRules().boolean(GameRuleId::BlockDrops);
            if (m_entities) {
                for (const auto& content : m_world->takeBlockEntityContents(hit->blockPos)) {
                    if (blockDrops)
                        m_entities->spawnItem(glm::dvec3(hit->blockPos) + glm::dvec3(0.5), content);
                }
            }
            const ItemStack& tool = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
            if(m_authority && m_entities && blockDrops) {
                m_entities->awardMiningExperience(glm::dvec3(breakPos)+glm::dvec3(.5),block,tool);
                if(auto* furnace=m_world->getBlockEntity(breakPos);furnace&&furnace->type==BlockEntityType::Furnace) {
                    m_entities->settleFurnaceExperience(glm::dvec3(breakPos)+glm::dvec3(.5),furnace->furnaceExperience);
                    furnace->furnaceExperience.clear();
                }
            }
            const auto drops = getBlockDrops(block, tool,
                static_cast<uint32_t>(hit->blockPos.x) * 73428767u ^
                static_cast<uint32_t>(hit->blockPos.y) * 912931u ^
                static_cast<uint32_t>(hit->blockPos.z) * 438289u);
            for (const auto& drop : drops) {
                if (!blockDrops) break;
                ItemStack remaining = drop;
                remaining.count = static_cast<uint8_t>(m_inventory.add(drop));
                if (!remaining.empty() && m_entities)
                    m_entities->spawnItem(glm::vec3(hit->blockPos) + glm::vec3(0.5f),
                                          remaining);
            }
            if (!tool.empty() && getItemProps(tool.id).maxDurability > 0) {
                auto& mutableTool = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
                EquipmentRules::damage(mutableTool, 1, m_equipmentRandom);
            }
            if (m_authority) m_survivalStats.addExhaustion(0.005f);
        }
        m_world->setBlock(breakPos.x, breakPos.y, breakPos.z, BlockId::AIR);
        if(m_entities && (block==BlockId::GOLD_ORE||block==BlockId::NETHER_GOLD_ORE))m_entities->angerPiglins(glm::dvec3(breakPos));
        if (m_blockBreakCallback) m_blockBreakCallback(breakPos, block);
        return true;
    }
    return false;
}

void Player::updateMining(float dt) {
    if(m_world->redstoneTickPending())return;
    if (!m_mining || m_gameMode != GameMode::Survival) return;
    m_miningSwingSeconds += dt;
    if (m_miningSwingSeconds >= 0.30f) {
        m_miningSwingSeconds = std::fmod(m_miningSwingSeconds, 0.30f);
        startSwing();
    }
    auto hit = m_world->raycast(getEyePosition(), m_forward, Config::REACH_DISTANCE);
    if (!hit) {
        m_miningTarget.reset();
        m_miningProgress = 0.0f;
        m_miningRequired = 0.0f;
        return;
    }
    if(m_world->pistonReserved(hit->blockPos)){m_miningProgress=0;return;}
    if(m_authority)m_world->touchRedstoneOre(hit->blockPos);
    if (!m_miningTarget || *m_miningTarget != hit->blockPos) {
        m_miningTarget = hit->blockPos;
        m_miningProgress = 0.0f;
        m_miningRequired = 0.0f;
    }
    const BlockId block = m_world->getBlock(
        hit->blockPos.x, hit->blockPos.y, hit->blockPos.z);
    const float required = miningSeconds(
        block, m_inventory.slot(static_cast<size_t>(m_selectedSlot)),
        isInWater() && !m_inventory.armor()[0].enchantment(EnchantmentId::AquaAffinity), !m_onGround);
    m_miningRequired = required;
    if (required < 0.0f) {
        m_miningProgress = 0.0f;
        return;
    }
    m_miningProgress += dt;
    if (required == 0.0f || m_miningProgress >= required) {
        breakBlock();
        m_miningTarget.reset();
        m_miningProgress = 0.0f;
        m_miningRequired = 0.0f;
    }
}

bool Player::tryUseInteractiveBlock() {
    if(!m_mouseLocked || m_gameMode==GameMode::Spectator || m_sneakInput || m_actionCooldown>0) return false;
    const auto hit=m_world->raycast(getEyePosition(),m_forward,Config::REACH_DISTANCE);
    if(!hit || !(m_world->interactRedstone(hit->blockPos) || m_world->interactDoor(hit->blockPos) || m_world->activateButton(hit->blockPos)))return false;
    startSwing();m_actionCooldown=.15f;return true;
}

bool Player::placeBlock() {
    if(m_entities && m_entities->useNativeMob(*this,m_roomPlayerId))return true;
    if(!m_sneakInput) {
        const auto target=m_world->raycast(getEyePosition(),m_forward,Config::REACH_DISTANCE);
        if(target && (m_world->interactRedstone(target->blockPos) || m_world->interactDoor(target->blockPos) || m_world->activateButton(target->blockPos))) return true;
    }
    const auto block=getItemProps(activeItem().id).placedBlock;
    if(!block)return placeBlockImpl();
    const auto hit=m_world->raycast(getEyePosition(),m_forward,Config::REACH_DISTANCE);
    if(!hit)return false;
    auto position=hit->blockPos+hit->faceNormal;
    if(const auto* behavior=Plugins::blockBehavior(m_world->getBlock(hit->blockPos.x,hit->blockPos.y,hit->blockPos.z)))if(behavior->replaceable)position=hit->blockPos;
    auto e=pluginEvent(MC_PLACE_PRE);e.x=position.x;e.y=position.y;e.z=position.z;
    e.block=static_cast<uint16_t>(*block);e.item=static_cast<uint16_t>(activeItem().id);
    if(!Plugins::dispatch(e))return false;
    if(!placeBlockImpl())return false;
    e.kind=MC_PLACE_POST;e.cancelled=0;Plugins::dispatch(e);return true;
}

bool Player::placeBlockImpl() {
    if(const auto* b=Plugins::itemBehavior(activeItem().id)) {
        if(!b->dimension.empty()&&Plugins::resolveDimension(b->dimension)!=static_cast<uint32_t>(m_world->dimension()))return false;
        if(!b->action.empty())return Plugins::actionDispatcher()&&Plugins::actionDispatcher()(m_roomPlayerId,b->action);
    }
    const ItemId selectedItem =
        m_inventory.slot(static_cast<size_t>(m_selectedSlot)).id;
    if(m_entities && (selectedItem==ItemId::ENDER_PEARL || (potionDefinition(selectedItem)&&potionDefinition(selectedItem)->splash))) {
        const auto type=selectedItem==ItemId::ENDER_PEARL?EntityType::EnderPearl:EntityType::ThrownPotion;
        m_entities->spawnNativeProjectile(type,getEyePosition()+glm::dvec3(m_forward)*.5,m_forward*(type==EntityType::EnderPearl?18.f:10.f)+m_velocity,m_roomPlayerId,{selectedItem,1,0},m_persistentIdentity);
        if(isSurvival()) {auto& selected=m_inventory.slot(size_t(m_selectedSlot));if(--selected.count==0)selected.clear();}
        m_actionCooldown=1.f;startSwing();return true;
    }
    if(const auto potion=potionDefinition(selectedItem);potion&&!potion->splash) {
        applyPotion(*potion);
        if(m_gameMode==GameMode::Survival)m_inventory.slot(static_cast<size_t>(m_selectedSlot))={ItemId::GLASS_BOTTLE,1,0};
        m_actionCooldown=1.6f;return true;
    }
    if(selectedItem==ItemId::WATER_BOTTLE||selectedItem==ItemId::AWKWARD_POTION) {
        if(m_gameMode==GameMode::Survival)m_inventory.slot(static_cast<size_t>(m_selectedSlot))={ItemId::GLASS_BOTTLE,1,0};
        m_actionCooldown=1.6f;return true;
    }
    if (m_gameMode == GameMode::Survival) {
        auto& selected = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
        if (!selected.empty() && getItemProps(selected.id).kind == ItemKind::Food) {
            if (!m_survivalStats.eat(selected.id)) return false;
            if (--selected.count == 0) selected.clear();
            return true;
        }
    }

    auto hit = m_world->raycast(getEyePosition(), m_forward, Config::REACH_DISTANCE);
    if (!hit) return false;

    glm::ivec3 placePos = hit->blockPos + hit->faceNormal;
    if(!dimensionRules(m_world->dimension()).contains(placePos.y))return false;
    const BlockId targetedBlock = m_world->getBlock(
        hit->blockPos.x, hit->blockPos.y, hit->blockPos.z);
    if(selectedItem==ItemId::GLASS_BOTTLE && (isWater(targetedBlock)||isWater(m_world->getBlock(placePos.x,placePos.y,placePos.z)))) {
        auto inventory=m_inventory;
        auto& selected=inventory.slot(static_cast<size_t>(m_selectedSlot));
        if(m_gameMode==GameMode::Survival&&selected.count==1)selected={ItemId::WATER_BOTTLE,1,0};
        else {
            if(m_gameMode==GameMode::Survival)--selected.count;
            if(inventory.add({ItemId::WATER_BOTTLE,1,0}))return false;
        }
        m_inventory=std::move(inventory);return true;
    }
    if(const auto* b=Plugins::blockBehavior(targetedBlock)) {
        if(!b->action.empty()){
            if(Plugins::content().extensions.actions.at(b->action).contextual()){if(Plugins::useDispatcher()&&Plugins::useDispatcher()(m_roomPlayerId,b->action))return true;}
            else return Plugins::actionDispatcher()&&Plugins::actionDispatcher()(m_roomPlayerId,b->action);
        }
        if(!b->harvest.empty()) {
            InventoryModel inventory=m_inventory;
            if(inventory.add({Plugins::resolveItem(b->harvest),static_cast<uint8_t>(b->harvestCount),0}))return false;
            m_world->setBlock(hit->blockPos.x,hit->blockPos.y,hit->blockPos.z,Plugins::resolveBlock(b->replacement));
            if(b->resetTicks)m_world->scheduleResource(hit->blockPos,targetedBlock,b->resetTicks);
            m_inventory=std::move(inventory);return true;
        }
    }
    if(const auto* b=Plugins::blockBehavior(targetedBlock))if(b->replaceable&&getItemProps(selectedItem).placedBlock)placePos=hit->blockPos;
    if(respawnAnchorCharge(targetedBlock)>=0) {
        if(m_bedCallback)m_bedCallback(hit->blockPos);return true;
    }
    if (isBed(targetedBlock)) {
        const auto foot = m_world->validBedFoot(hit->blockPos);
        if (!foot) return false;
        if (m_bedCallback) m_bedCallback(*foot);
        return true;
    }

    const ItemId activeItem = selectedItem;
    const auto& activeProperties = getItemProps(activeItem);
    const auto* pluginEgg=Plugins::pluginItem(activeItem);
    const bool hasPluginEgg=pluginEgg&&pluginEgg->spawnEntity!=MC_INVALID_ID;
    if (m_gameMode == GameMode::Creative && (activeProperties.spawnEggMob||hasPluginEgg)) {
        if (m_entities) {
            const glm::dvec3 spawnPosition(
                static_cast<double>(placePos.x) + 0.5,
                static_cast<double>(placePos.y),
                static_cast<double>(placePos.z) + 0.5);
            m_entities->spawnMob(
                hasPluginEgg?static_cast<EntityType>(pluginEgg->spawnEntity):entityTypeForSpawnEgg(*activeProperties.spawnEggMob),
                spawnPosition);
        }
        return m_entities != nullptr;
    }
    if (activeItem == ItemId::FLINT_AND_STEEL) {
        bool used = NetherPortal::ignite(*m_world,placePos);
        if(used) {}
        else if (targetedBlock == BlockId::TNT && m_entities) {
            m_entities->primeTnt(hit->blockPos,4.f,true,true);
            used = true;
        } else if (m_world->getBlock(placePos.x, placePos.y, placePos.z) == BlockId::AIR &&
                   (isSolid(targetedBlock) || isFlammable(targetedBlock))) {
            m_world->setBlock(placePos.x, placePos.y, placePos.z, targetedBlock==BlockId::SOUL_SAND||targetedBlock==BlockId::SOUL_SOIL?BlockId::SOUL_FIRE:BlockId::FIRE);
            used = true;
        }
        if (used && m_gameMode == GameMode::Survival) {
            auto& stack = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
            EquipmentRules::damage(stack, 1, m_equipmentRandom);
        }
        return used;
    }

    BlockId placed = activeProperties.placedBlock.value_or(BlockId::AIR);
    if(isNetherWart(placed)&&targetedBlock!=BlockId::SOUL_SAND)return false;
    if(!Plugins::availableBlock(placed)||!Plugins::availableItem(activeItem))return false;
    auto& selectedStack=m_inventory.slot(static_cast<size_t>(m_selectedSlot));
    if(canTillBlock(selectedStack.id,targetedBlock,hit->faceNormal.y)){
        m_world->setBlock(hit->blockPos.x,hit->blockPos.y,hit->blockPos.z,
                         BlockId::FARMLAND);
        if(m_gameMode==GameMode::Survival) EquipmentRules::damage(selectedStack,1,m_equipmentRandom);
        return true;
    }
    if (m_gameMode == GameMode::Creative && placed == BlockId::AIR) return false;
    if (m_gameMode == GameMode::Survival) {
        auto& stack = selectedStack;
        if (stack.empty()) return false;
        const auto& props = getItemProps(stack.id);
        const BlockId hitBlock = targetedBlock;
        if (stack.id == ItemId::WHEAT_SEEDS && isFarmland(hitBlock) &&
            hit->faceNormal.y > 0 && m_world->getBlock(
                placePos.x, placePos.y, placePos.z) == BlockId::AIR) {
            m_world->setBlock(placePos.x, placePos.y, placePos.z, BlockId::WHEAT_0);
            if (--stack.count == 0) stack.clear();
            return true;
        }
        if (!props.placedBlock) return false;
        placed = *props.placedBlock;
        if (isSapling(placed)) {
            if (hit->faceNormal.y <= 0 ||
                (hitBlock != BlockId::GRASS && hitBlock != BlockId::DIRT &&
                 hitBlock != BlockId::PODZOL) ||
                m_world->getBlock(placePos.x, placePos.y, placePos.z) != BlockId::AIR)
                return false;
        }
    }

    if (isNaturalDecoration(placed) &&
        (hit->faceNormal.y <= 0 ||
         m_world->getBlock(placePos.x, placePos.y, placePos.z) != BlockId::AIR ||
         !supportsNaturalDecoration(placed, m_world->getBlock(
             placePos.x, placePos.y - 1, placePos.z)))) return false;

    if (isAnvil(placed)) {
        const unsigned direction = static_cast<unsigned>(bedDirectionFromHorizontal({m_forward.x, m_forward.z}));
        placed = static_cast<BlockId>(static_cast<uint16_t>((direction & 1) ? BlockId::ANVIL_EAST : BlockId::ANVIL) + anvilDamage(placed));
    }
    if (isGrindstone(placed)) {
        const unsigned direction = static_cast<unsigned>(bedDirectionFromHorizontal({m_forward.x, m_forward.z}));
        const unsigned mount = hit->faceNormal.y > 0 ? 0 : hit->faceNormal.y < 0 ? 2 : 1;
        const unsigned facing = mount == 1 ? static_cast<unsigned>(bedDirectionFromHorizontal({float(hit->faceNormal.x), float(hit->faceNormal.z)})) : direction;
        placed = grindstoneBlock(mount * 4 + facing);
    }
    DoorState door; ButtonState buttonState;
    if(decodeDoor(placed,door)) {
        if(hit->faceNormal.y<=0) return false;
        const float yawRadians=glm::radians(m_yaw);
        door.direction=bedDirectionFromHorizontal({std::sin(yawRadians),std::cos(yawRadians)});
        const glm::ivec3 out=bedDirectionOffset(door.direction), right(-out.z,0,out.x);
        DoorState neighbor;
        const auto left=placePos-right, rightPos=placePos+right;
        const bool leftDoor=decodeDoor(m_world->getBlock(left.x,left.y,left.z),neighbor) &&
            sameDoorFamily(neighbor,door) && neighbor.direction==door.direction && !neighbor.upper;
        const bool rightDoor=decodeDoor(m_world->getBlock(rightPos.x,rightPos.y,rightPos.z),neighbor) &&
            sameDoorFamily(neighbor,door) && neighbor.direction==door.direction && !neighbor.upper;
        const glm::dvec3 local=hit->hitPosition-glm::floor(hit->hitPosition);
        const auto obstructed=[&](const glm::ivec3& p) {
            return int(isFullCollisionBlock(m_world->getBlock(p.x,p.y,p.z)))+
                int(isFullCollisionBlock(m_world->getBlock(p.x,p.y+1,p.z)));
        };
        const int leftSolid=obstructed(left),rightSolid=obstructed(rightPos);
        door.rightHinge=leftDoor || (!rightDoor && (leftSolid>rightSolid || (leftSolid==rightSolid &&
            (right.x? (right.x>0?local.x:1-local.x):(right.z>0?local.z:1-local.z))>.5)));
        const BlockId bottom=doorBlock(door); door.upper=true;
        if(collidesWithPlayer(placePos,bottom) ||
           collidesWithPlayer(placePos+glm::ivec3(0,1,0),doorBlock(door)) ||
           !m_world->placeDoor(placePos,door)) return false;
        if(m_gameMode==GameMode::Survival && --selectedStack.count==0) selectedStack.clear();
        return true;
    }
    if(auto state=Redstone::blockState(placed)) {
        const auto flat=std::abs(m_forward.x)>std::abs(m_forward.z)?(m_forward.x>0?Redstone::Face::East:Redstone::Face::West):(m_forward.z>0?Redstone::Face::South:Redstone::Face::North);
        if(state->kind==Redstone::Kind::Lever || state->kind==Redstone::Kind::Torch) {
            for(uint8_t face=0;face<6;++face)if(Redstone::vector(Redstone::offset(static_cast<Redstone::Face>(face)))==hit->faceNormal)state->facing=static_cast<Redstone::Face>(face);
            if(state->kind==Redstone::Kind::Torch && state->facing==Redstone::Face::Down)return false;
        } else if(state->kind==Redstone::Kind::Repeater || state->kind==Redstone::Kind::Comparator)state->facing=flat;
        else if(state->kind==Redstone::Kind::Piston || state->kind==Redstone::Kind::Observer)state->facing=std::abs(m_forward.y)>.7f?(m_forward.y>0?Redstone::Face::Up:Redstone::Face::Down):Redstone::opposite(flat);
        if(!m_world->placeRedstone(placePos,Redstone::block(*state)))return false;
        if(m_gameMode==GameMode::Survival && --selectedStack.count==0)selectedStack.clear();
        return true;
    }
    if(decodeButton(placed,buttonState)) {
        for(uint8_t f=0;f<6;++f)
            if(faceOffset(static_cast<FaceDir>(f))==hit->faceNormal) buttonState.attachment=static_cast<FaceDir>(f);
        const float yawRadians=glm::radians(m_yaw);
        buttonState.direction=bedDirectionFromHorizontal({std::sin(yawRadians),std::cos(yawRadians)});
        if(!m_world->placeButton(placePos,buttonState)) return false;
        if(m_gameMode==GameMode::Survival && --selectedStack.count==0) selectedStack.clear();
        return true;
    }

    if(const auto* behavior=Plugins::blockBehavior(placed)) {
        const auto support=placePos+glm::ivec3(0,behavior->support==2?1:-1,0);
        if(behavior->support&&!blockSupportsFace(m_world->getBlock(support.x,support.y,support.z),behavior->support==2?FaceDir::BOTTOM:FaceDir::TOP))return false;
    }
    ArchitecturalBlockState selectedArchitecture;
    if (activeItem == ItemId::POINTED_DRIPSTONE) {
        if (hit->faceNormal.y == 0) return false;
        placed = pointedDripstoneForPlacementFace(hit->faceNormal.y);
    }
    if ((placed == BlockId::HANGING_ROOTS || placed == BlockId::HANGING_CLOUD_VINE) &&
        hit->faceNormal.y >= 0)
        return false;
    if ((placed == BlockId::GLOW_FERN ||
         placed == BlockId::RESONANT_CRYSTAL) && hit->faceNormal.y <= 0)
        return false;
    if (decodeArchitecturalBlock(placed, selectedArchitecture)) {
        ArchitecturalBlockState targetedArchitecture;
        const double localHitY = hit->hitPosition.y -
            std::floor(hit->hitPosition.y);
        const bool mergeLowerSlab = hit->faceNormal.y > 0 ||
            (hit->faceNormal.y == 0 && localHitY > 0.5);
        const bool mergeUpperSlab = hit->faceNormal.y < 0 ||
            (hit->faceNormal.y == 0 && localHitY < 0.5);
        if (selectedArchitecture.shape == RenderShape::Slab &&
            decodeArchitecturalBlock(targetedBlock, targetedArchitecture) &&
            targetedArchitecture.shape == RenderShape::Slab &&
            sameArchitecturalFamily(targetedArchitecture, selectedArchitecture) &&
            ((targetedArchitecture.half == BlockHalf::Bottom && mergeLowerSlab) ||
             (targetedArchitecture.half == BlockHalf::Top && mergeUpperSlab))) {
            const BlockId full = architecturalFullBlock(selectedArchitecture);
            if (collidesWithPlayer(hit->blockPos, full)) return false;
            m_world->setBlock(hit->blockPos.x, hit->blockPos.y,
                             hit->blockPos.z, full);
            if (m_gameMode == GameMode::Survival && --selectedStack.count == 0)
                selectedStack.clear();
            return true;
        }
        const BlockHalf half = hit->faceNormal.y < 0 ||
            (hit->faceNormal.y == 0 && localHitY > 0.5)
            ? BlockHalf::Top : BlockHalf::Bottom;
        if (selectedArchitecture.shape == RenderShape::Slab) {
            selectedArchitecture.half=half;
            placed = architecturalStateBlock(selectedArchitecture);
        } else {
            const float yawRadians = glm::radians(m_yaw);
            const BedDirection direction = bedDirectionFromHorizontal(
                glm::vec2(std::sin(yawRadians), std::cos(yawRadians)));
            selectedArchitecture.half=half;selectedArchitecture.direction=direction;
            placed = architecturalStateBlock(selectedArchitecture);
        }
    }

    if (isBed(placed)) {
        if (hit->faceNormal.y <= 0) return false;
        const float yawRadians = glm::radians(m_yaw);
        const BedDirection direction = bedDirectionFromHorizontal(
            glm::vec2(std::sin(yawRadians), std::cos(yawRadians)));
        const glm::ivec3 headPos = placePos + bedDirectionOffset(direction);
        if (collidesWithPlayer(placePos, bedBlock(BedPart::Foot, direction)) ||
            collidesWithPlayer(headPos, bedBlock(BedPart::Head, direction)) ||
            !m_world->placeBed(placePos, direction)) {
            return false;
        }
        if (m_gameMode == GameMode::Survival) {
            auto& stack = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
            if (--stack.count == 0) stack.clear();
        }
        return true;
    }

    if (!collidesWithPlayer(placePos, placed)) {
        if (placed == BlockId::SUNFLOWER_BOTTOM) {
            const BlockId soil = m_world->getBlock(
                placePos.x, placePos.y - 1, placePos.z);
            if (hit->faceNormal.y <= 0 ||
                (soil != BlockId::GRASS && soil != BlockId::DIRT &&
                 soil != BlockId::PODZOL) ||
                !dimensionRules(m_world->dimension()).contains(placePos.y+1) ||
                m_world->getBlock(placePos.x, placePos.y, placePos.z) != BlockId::AIR ||
                m_world->getBlock(placePos.x, placePos.y + 1, placePos.z) != BlockId::AIR ||
                collidesWithPlayer(placePos + glm::ivec3(0, 1, 0)))
                return false;
        }
        if(!BlockBehaviorRegistry::canSurvive(placed,m_world->getBlock(placePos.x,placePos.y-1,placePos.z)))return false;
        m_world->placePlayerBlock(placePos,placed);
        if(placed==BlockId::SUNFLOWER_BOTTOM &&
           m_world->getLoadedBlock(placePos.x,placePos.y,placePos.z)!=placed)return false;
        if (m_gameMode == GameMode::Survival) {
            auto& stack = m_inventory.slot(static_cast<size_t>(m_selectedSlot));
            if (--stack.count == 0) stack.clear();
        }
        return true;
    }
    return false;
}

bool Player::collidesWithPlayer(const glm::ivec3& blockPos, BlockId block) const {
    float halfW = Config::PLAYER_WIDTH / 2.0f;
    float px = m_position.x, py = m_position.y, pz = m_position.z;
    int bx = blockPos.x, by = blockPos.y, bz = blockPos.z;

    const BlockCollisionBoxes boxes = blockCollisionBoxes(block);
    for (uint8_t i = 0; i < boxes.count; ++i) {
        const BlockCollisionBox& box = boxes.boxes[i];
        if (bx + box.min.x < px + halfW && bx + box.max.x > px - halfW &&
            by + box.min.y < py + PlayerPhysics::dimensions(m_pose).height &&
            by + box.max.y > py &&
            bz + box.min.z < pz + halfW && bz + box.max.z > pz - halfW)
            return true;
    }
    return false;
}

void Player::applyReplicaVisualState(const PlayerVisualState& state) {
    if (m_authority) return;
    m_swingSequence = state.swingSequence; m_swingProgress = state.swingProgress;
    m_blocking = state.blocking; m_bowCharging = state.bowCharging;
    m_bowChargeSeconds = BOW_FULL_CHARGE_SECONDS * (std::sqrt(1 + 3 * state.bowCharge) - 1);
    const float speed = getItemProps(activeItem().id).attackSpeed > 0 ? getItemProps(activeItem().id).attackSpeed : CombatRules::DEFAULT_ATTACK_SPEED;
    m_attackTicks = std::max(0.0f, state.attackStrength * CombatRules::attackCooldownTicks(speed) - .5f);
}

bool Player::pluginClimbing() const{
    if(m_gameMode==GameMode::Spectator)return false;
    const auto p=glm::ivec3(glm::floor(m_position));
    for(int y=p.y;y<=int(std::floor(m_position.y+PlayerPhysics::dimensions(m_pose).height));++y) {
        const auto block=m_world->getBlock(p.x,y,p.z);
        if(block==BlockId::WEEPING_VINES||block==BlockId::TWISTING_VINES)return true;
        if(const auto* b=Plugins::blockBehavior(block))if(b->climbable)return true;
    }
    return false;
}
std::optional<glm::dvec3> Player::pluginTarget() const{
    const auto* b=Plugins::itemBehavior(activeItem().id);if(!b||b->action.empty()||!Plugins::targetDispatcher())return {};
    MC_ActionTarget target{};target.size=sizeof(target);if(!Plugins::targetDispatcher()(m_roomPlayerId,b->action,true,target)||!target.valid||target.dimension!=static_cast<uint32_t>(m_world->dimension()))return {};
    return glm::dvec3(target.position[0],target.position[1],target.position[2]);
}

void Player::applyPotion(const PotionDefinition& potion,float intensity) {
    const auto& e=potion.effect;
    if(e.type==StatusEffectType::FireResistance)extinguish();
    if(e.type==StatusEffectType::Healing)m_survivalStats.heal(float(4u<<e.amplifier)*intensity);
    else if(e.type==StatusEffectType::Harming)takeDamage(float(6u<<e.amplifier)*intensity,true);
    else m_effects.apply(e.type,e.amplifier,static_cast<uint32_t>(e.remaining*intensity));
}
void Player::tickStatusEffects(float dt) {
    if(!m_authority)return;
    m_effectRemainder+=std::max(0.f,dt)*20;
    while(m_effectRemainder>=1) {
        m_effects.tick([&](float amount){m_survivalStats.heal(amount);},[&](float amount){takeDamage(amount,true);});
        m_effectRemainder-=1;
    }
}

void Player::pushPiston(const Redstone::PistonSweep& sweep) {
    if(isSpectator())return;
    const auto delta=Redstone::sweptPush(sweep,m_position,{Config::PLAYER_WIDTH,currentHeight(),Config::PLAYER_WIDTH});
    const auto destination=m_position+delta;
    if(glm::dot(delta,delta)>0 && !checkCollision(destination.x,destination.y,destination.z,currentHeight()))setPosition(destination);
}
