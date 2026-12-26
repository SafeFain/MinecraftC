#include "ui/SettingsMenu.h"
#include "ui/UIRenderer.h"
#include "ui/UIStyle.h"
#include "Config.h"
#include "core/Utf8.h"
#include "ui/TouchControls.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

SettingsMenu::SettingsMenu(ClientSettings& settings,
                           std::function<void()> onChanged,
                           std::function<void()> onBack,
                           const Localization& localization,
                           std::function<VoxelGiStatus()> giStatus, MenuBackdrop backdrop,
                           std::function<void()> onPerformance)
    : m_backdrop(backdrop), m_onBack(std::move(onBack)), m_onChanged(std::move(onChanged)),
      m_onPerformance(std::move(onPerformance)), m_settings(settings), m_localization(localization),
      m_giStatus(std::move(giStatus)) {
    for (int i=0;i<int(settings.groups.size());++i)
        if(settings.active==settings.groups[i].slots) {m_group=i;break;}
    refreshButtons();
}

std::string SettingsMenu::labelForRenderDist() const {
    return m_localization.format(
        "settings.render_distance", {std::to_string(m_settings.renderDistance)});
}
std::string SettingsMenu::frameRateLabel() const {
    return m_localization.format(
        "settings.frame_rate", {std::to_string(m_settings.frameRateLimit)});
}
std::string SettingsMenu::labelForCloudRenderDist() const {
    return m_localization.format(
        "settings.cloud_distance", {std::to_string(m_settings.cloudRenderDistance)});
}
std::string SettingsMenu::labelForAutoJump() const {
    return m_localization.format("settings.auto_jump", {m_localization.text(
        m_settings.autoJump ? "common.on" : "common.off")});
}

void SettingsMenu::cycleRenderDistance() {
    constexpr int options[] = {2,4,6,8,10,12,16};
    auto it = std::find(std::begin(options), std::end(options), m_settings.renderDistance);
    m_settings.renderDistance = options[(it == std::end(options) ? 0 :
        (static_cast<int>(it - std::begin(options)) + 1) % 7)];
    m_onChanged(); refreshButtons();
}
void SettingsMenu::toggleCloudRendering() {
    m_settings.renderClouds = !m_settings.renderClouds;
    m_settings.markGraphicsCustom();
    m_onChanged(); refreshButtons();
}
void SettingsMenu::cycleCloudRenderDistance() {
    constexpr int options[] = {64,96,128,192,256,512,1024};
    auto it = std::find(std::begin(options), std::end(options),
                        m_settings.cloudRenderDistance);
    m_settings.cloudRenderDistance = options[(it == std::end(options) ? 0 :
        (static_cast<int>(it - std::begin(options)) + 1) % 7)];
    m_onChanged(); refreshButtons();
}
void SettingsMenu::toggleAutoJump() {
    m_settings.autoJump = !m_settings.autoJump; m_onChanged(); refreshButtons();
}

void SettingsMenu::showPage(SettingsPage page) {
    m_detail=m_device=m_conflict=-1;
    m_naming=m_arrange=m_searching=false;
    m_search.setText("");
    m_contextFilter=-1;
    m_page = page;
    resetTransition();
    m_rowOffset=0;m_layoutSelection=-1;
    m_selectedIdx = 0;
    m_controlOffset = 0;
    m_captureAction = -1;
    m_lodDistanceEditing = false;
    m_lodDistanceInvalid = false;
    m_lodWarningPending = false;
    refreshButtons();
}

void SettingsMenu::focusPerformance() {
    if (m_performanceButton < 0) return;
    m_buttons[m_selectedIdx].setSelected(false);
    m_selectedIdx = m_performanceButton;
    m_buttons[m_selectedIdx].setSelected(true);
}

void SettingsMenu::refreshButtons() {
    m_performanceButton = -1;
    const bool preserve = m_page==m_buttonPage && m_controlOffset==m_buttonControlOffset;
    m_buttonPage=m_page;m_buttonControlOffset=m_controlOffset;
    auto previous=std::move(m_buttons);
    m_buttons.clear();
    onPointerCancel();
    m_frameRateButton = -1;
    m_volumeButtons.fill(-1);
    m_backButton = -1;
    m_frameRateDragging = false;
    m_volumeDragging = -1;
    if(m_device>=0) profileButtons();
    else if(m_detail>=0) editBindings();
    else if (m_page == SettingsPage::General) {
        m_buttons.emplace_back(labelForAutoJump(), [this]{ toggleAutoJump(); });
        m_buttons.emplace_back(m_localization.text("settings.video"), [this]{
            showPage(SettingsPage::Video);
        });
        m_buttons.emplace_back(m_localization.text("settings.audio"), [this]{
            showPage(SettingsPage::Audio);
        });
        m_buttons.emplace_back(m_localization.text("settings.key_bindings"), [this]{
            showPage(SettingsPage::KeyBindings);
        });
        if (m_onPerformance) {
            m_performanceButton = static_cast<int>(m_buttons.size());
            m_buttons.emplace_back(m_localization.text("perf.title"), [this] {
                focusPerformance();
                m_onPerformance();
            });
        }
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("common.back"), m_onBack);
    } else if (m_page == SettingsPage::Audio) {
        for (size_t index = 0; index < m_volumeButtons.size(); ++index) {
            m_volumeButtons[index] = static_cast<int>(m_buttons.size());
            m_buttons.emplace_back(volumeLabel(index), [this, index] {
                adjustVolume(index, 10);
            });
        }
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back"), [this] {
            showPage(SettingsPage::General);
        });
    } else if (m_page == SettingsPage::Video) {
        m_frameRateButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(frameRateLabel(), [this] {
            m_settings.frameRateLimit += 10;
            if (m_settings.frameRateLimit > ClientSettings::MAX_FRAME_RATE)
                m_settings.frameRateLimit = ClientSettings::MIN_FRAME_RATE;
            m_onChanged();
            refreshButtons();
        });
        m_buttons.emplace_back(labelForRenderDist(), [this]{ cycleRenderDistance(); });
        const char* visualName = "settings.visual_custom";
        switch (m_settings.graphicsPreset) {
            case GraphicsPreset::Low: visualName = "settings.visual_low"; break;
            case GraphicsPreset::Medium: visualName = "settings.visual_medium"; break;
            case GraphicsPreset::High: visualName = "settings.visual_high"; break;
            case GraphicsPreset::VeryHigh: visualName = "settings.visual_very_high"; break;
            case GraphicsPreset::Ultra: visualName = "settings.visual_ultra"; break;
            case GraphicsPreset::Custom: break;
        }
        m_buttons.emplace_back(m_localization.format("settings.visual_quality", {
            m_localization.text(visualName)}),
            [this]{
                showPage(SettingsPage::Quality);
            });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_visuals", {
            m_localization.text(m_settings.enhancedVisuals
                ? "common.on" : "common.off")}), [this]{
                m_settings.enhancedVisuals = !m_settings.enhancedVisuals;
                m_settings.enhancedVisual.enabled = m_settings.enhancedVisuals;
                m_settings.markGraphicsCustom();
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.text("settings.enhanced_details"), [this]{
            showPage(SettingsPage::EnhancedVisuals);
        });
        m_buttons.emplace_back(m_localization.format("settings.smooth_lighting", {
            m_localization.text(m_settings.smoothLighting ? "common.on" : "common.off")}), [this]{
                m_settings.smoothLighting = !m_settings.smoothLighting;
                m_settings.markGraphicsCustom();
                m_onChanged(); refreshButtons();
            });
        const char* shadowNames[] = {"common.off", "settings.shadow_low",
            "settings.shadow_medium", "settings.shadow_high"};
        m_buttons.emplace_back(m_localization.format("settings.shadows", {
            m_localization.text(shadowNames[static_cast<int>(m_settings.shadowQuality)])}), [this]{
                m_settings.shadowQuality = static_cast<ShadowQuality>(
                    (static_cast<int>(m_settings.shadowQuality) + 1) % 4);
                m_settings.markGraphicsCustom();
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.transparent_leaves", {
            m_localization.text(m_settings.transparentLeaves
                ? "common.on" : "common.off")}), [this]{
                m_settings.transparentLeaves = !m_settings.transparentLeaves;
                m_settings.markGraphicsCustom();
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.clouds", {
            m_localization.text(m_settings.renderClouds ? "common.on" : "common.off")}),
            [this]{ toggleCloudRendering(); });
        m_buttons.emplace_back(labelForCloudRenderDist(),
                               [this]{ cycleCloudRenderDistance(); });
        const char* indicatorNames[] = {
            "settings.attack_crosshair", "settings.attack_hotbar",
            "settings.attack_off"};
        m_buttons.emplace_back(m_localization.format("settings.attack_indicator", {
            m_localization.text(indicatorNames[
                static_cast<int>(m_settings.attackIndicator)])}), [this] {
            m_settings.attackIndicator = static_cast<AttackIndicator>(
                (static_cast<int>(m_settings.attackIndicator) + 1) % 3);
            m_onChanged();
            refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.gui_scale", {
            m_settings.guiScale == 0 ? m_localization.text("common.auto") :
            std::to_string(m_settings.guiScale) + "x"}), [this]{
                m_settings.guiScale = (m_settings.guiScale + 1) % 5;
                m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.text("settings.lod"), [this]{
            showPage(SettingsPage::Lod);
        });
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back"), [this]{
            showPage(SettingsPage::General);
        });
    } else if (m_page == SettingsPage::Quality) {
        static constexpr const char* names[] = {"settings.visual_low", "settings.visual_medium",
            "settings.visual_high", "settings.visual_very_high", "settings.visual_ultra"};
        for (size_t i = 0; i < VISUAL_QUALITY_ORDER.size(); ++i) {
            const auto preset = presetForVisualQuality(VISUAL_QUALITY_ORDER[i]);
            m_buttons.emplace_back(m_localization.text(names[i]), [this, preset] {
                m_settings.applyGraphicsPreset(preset);
                m_onChanged();
                refreshButtons();
            });
            m_buttons.back().setPrimary(m_settings.graphicsPreset == preset);
        }
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("common.back"), [this] {
            showPage(SettingsPage::Video);
        });
    } else if (m_page == SettingsPage::EnhancedVisuals) {
        auto& settings = m_settings.enhancedVisual;
        const auto onOff = [this](bool value) {
            return m_localization.text(value ? "common.on" : "common.off");
        };
        const auto percent = [](uint8_t value) {
            return std::to_string(static_cast<int>(value)) + "%";
        };
        const auto cycle = [this](uint8_t& value) {
            m_settings.markGraphicsCustom();
            value = static_cast<uint8_t>(value >= 100 ? 0 : value + 25);
            m_onChanged(); refreshButtons();
        };
        m_buttons.emplace_back(m_localization.format("settings.enhanced_bloom", {onOff(settings.bloom)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.bloom = !m_settings.enhancedVisual.bloom; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_bloom_strength", {percent(settings.bloomStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.bloomStrength); });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_ao", {onOff(settings.ambientOcclusion)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.ambientOcclusion = !m_settings.enhancedVisual.ambientOcclusion; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_ao_strength", {percent(settings.ambientOcclusionStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.ambientOcclusionStrength); });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_shafts", {onOff(settings.lightShafts)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.lightShafts = !m_settings.enhancedVisual.lightShafts; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_shaft_strength", {percent(settings.lightShaftStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.lightShaftStrength); });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_reflections", {onOff(settings.reflections)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.reflections = !m_settings.enhancedVisual.reflections; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_reflection_strength", {percent(settings.reflectionStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.reflectionStrength); });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_atmosphere", {onOff(settings.atmosphere)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.atmosphere = !m_settings.enhancedVisual.atmosphere; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_atmosphere_strength", {percent(settings.atmosphereStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.atmosphereStrength); });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_material", {onOff(settings.materialMotion)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.materialMotion = !m_settings.enhancedVisual.materialMotion; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_material_strength", {percent(settings.materialMotionStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.materialMotionStrength); });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_particles", {onOff(settings.ambientParticles)}), [this]{
            m_settings.markGraphicsCustom();
            m_settings.enhancedVisual.ambientParticles = !m_settings.enhancedVisual.ambientParticles; m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.enhanced_particle_strength", {percent(settings.ambientParticleStrength)}), [this, cycle]{ cycle(m_settings.enhancedVisual.ambientParticleStrength); });
        const VoxelGiStatus giRuntime = m_giStatus ? m_giStatus() : VoxelGiStatus{};
        m_displayedGiStatus = giRuntime;
        const std::string giValue = settings.gi.enabled &&
            giRuntime.availability != VoxelGiAvailability::Available
            ? m_localization.text("settings.gi_unavailable")
            : settings.gi.enabled && (!giRuntime.active || settings.gi.strength == 0)
                ? m_localization.text("settings.gi_inactive")
                : onOff(settings.gi.enabled);
        m_buttons.emplace_back(m_localization.format("settings.gi_enabled", {
            giValue}), [this]{
                m_settings.markGraphicsCustom();
                m_settings.enhancedVisual.gi.enabled =
                    !m_settings.enhancedVisual.gi.enabled;
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.gi_strength", {
            percent(settings.gi.strength)}), [this, cycle]{
                cycle(m_settings.enhancedVisual.gi.strength);
            });
        m_buttons.emplace_back(m_localization.format("settings.gi_distance", {
            std::to_string(settings.gi.distance)}), [this]{
                constexpr uint16_t distances[] = {32, 64, 128, 256};
                const auto found = std::find(std::begin(distances),
                    std::end(distances), m_settings.enhancedVisual.gi.distance);
                const size_t index = found == std::end(distances) ? 0u :
                    (static_cast<size_t>(found - std::begin(distances)) + 1u) % 4u;
                m_settings.enhancedVisual.gi.distance = distances[index];
                m_settings.markGraphicsCustom();
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.gi_temporal", {
            percent(settings.gi.temporalStability)}), [this, cycle]{
                cycle(m_settings.enhancedVisual.gi.temporalStability);
            });
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back"), [this]{ showPage(SettingsPage::Video); });
    } else if (m_page == SettingsPage::Lod) {
        if (m_lodWarningPending) {
            m_buttons.emplace_back(m_localization.text("settings.lod_warning_apply"), [this] {
                m_settings.lodDistanceChunks = m_pendingLodDistance;
                m_lodWarningPending = false;
                m_onChanged();
                refreshButtons();
            });
            m_backButton = static_cast<int>(m_buttons.size());
            m_buttons.emplace_back(m_localization.text("common.cancel"), [this] {
                m_lodWarningPending = false;
                refreshButtons();
            });
        } else {
            m_buttons.emplace_back(m_localization.format("settings.lod_enabled", {
                m_localization.text(m_settings.lodEnabled ? "common.on" : "common.off")}),
                [this] {
                    m_settings.lodEnabled = !m_settings.lodEnabled;
                    m_onChanged(); refreshButtons();
                });
            const std::string distance = m_lodDistanceEditing
                ? "> " + m_lodDistanceText.text() + "_ <"
                : std::to_string(m_settings.lodDistanceChunks);
            m_buttons.emplace_back(m_localization.format(
                "settings.lod_distance", {distance}), [this] { beginLodDistanceEdit(); });
            const char* aggressiveness[] = {
                "settings.lod_power_saver", "settings.lod_balanced",
                "settings.lod_fast", "settings.lod_extreme"};
            m_buttons.emplace_back(m_localization.format("settings.lod_aggressiveness", {
                m_localization.text(aggressiveness[
                    static_cast<int>(m_settings.lodAggressiveness)])}), [this] {
                m_settings.lodAggressiveness = static_cast<LodAggressiveness>(
                    (static_cast<int>(m_settings.lodAggressiveness) + 1) % 4);
                m_onChanged(); refreshButtons();
            });
            const char* precision[] = {
                "settings.lod_low", "settings.lod_medium",
                "settings.lod_high", "settings.lod_ultra"};
            m_buttons.emplace_back(m_localization.format("settings.lod_precision", {
                m_localization.text(precision[static_cast<int>(m_settings.lodPrecision)])}),
                [this] {
                    m_settings.lodPrecision = static_cast<LodPrecision>(
                        (static_cast<int>(m_settings.lodPrecision) + 1) % 4);
                    m_onChanged(); refreshButtons();
                });
            m_backButton = static_cast<int>(m_buttons.size());
            m_buttons.emplace_back(m_localization.text("settings.lod_back"), [this] {
                showPage(SettingsPage::Video);
            });
        }
    } else if (m_page == SettingsPage::KeyBindings) {
        m_buttons.emplace_back(m_localization.text("settings.keyboard_mouse"), [this]{
            showPage(SettingsPage::KeyboardMouse);
        });
        m_buttons.emplace_back(m_localization.text("settings.controller"), [this]{
            showPage(SettingsPage::Controller);
        });
        m_buttons.emplace_back(m_localization.text("settings.touch_controls"), [this]{
            showPage(SettingsPage::Touch);
        });
        m_buttons.emplace_back(m_localization.text("controls.profiles"),[this]{m_device=0;refreshButtons();});
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back"), [this]{
            showPage(SettingsPage::General);
        });
    } else if (m_page == SettingsPage::KeyboardMouse) {
        std::ostringstream sensitivity;
        sensitivity << std::fixed << std::setprecision(2) << m_settings.mouseSensitivity;
        m_buttons.emplace_back(m_localization.format(
            "settings.sensitivity", {sensitivity.str()}), [this]{
            m_settings.mouseSensitivity += 0.05f;
            if (m_settings.mouseSensitivity > 0.50f) m_settings.mouseSensitivity = 0.05f;
            m_onChanged(); refreshButtons();
        });
        m_buttons.emplace_back(m_localization.format("settings.invert_y", {
            m_localization.text(m_settings.invertMouseY ? "common.on" : "common.off")}), [this]{
                m_settings.invertMouseY = !m_settings.invertMouseY; m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.toggle_sneak", {
            m_localization.text(m_settings.toggleSneak ? "common.on" : "common.off")}), [this]{
                m_settings.toggleSneak = !m_settings.toggleSneak;
                m_onChanged(); refreshButtons();
            });
        bindingList();
        m_buttons.emplace_back(m_localization.text("settings.reset"), [this]{
            m_settings.resetBindings(); m_onChanged(); refreshButtons();
        });
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back_to_bindings"), [this]{
            showPage(SettingsPage::KeyBindings);
        });
    } else if (m_page == SettingsPage::Controller) {
        bindingList();
        const auto decimal = [](float value) {
            std::ostringstream out;
            out << std::fixed << std::setprecision(2) << value;
            return out.str();
        };
        m_buttons.emplace_back(m_localization.format("settings.controller_deadzone", {
            decimal(m_settings.gamepadDeadzone)}), [this] {
                m_settings.gamepadDeadzone += .02f;
                if (m_settings.gamepadDeadzone > .5001f)
                    m_settings.gamepadDeadzone = .10f;
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.controller_sensitivity", {
            decimal(m_settings.gamepadLookSensitivity)}), [this] {
                m_settings.gamepadLookSensitivity += .25f;
                if (m_settings.gamepadLookSensitivity > 3.001f)
                    m_settings.gamepadLookSensitivity = .25f;
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.format("settings.controller_invert_y", {
            m_localization.text(m_settings.invertGamepadY
                ? "common.on" : "common.off")}), [this] {
                    m_settings.invertGamepadY = !m_settings.invertGamepadY;
                    m_onChanged(); refreshButtons();
                });
        m_buttons.emplace_back(m_localization.format("settings.controller_vibration", {
            decimal(m_settings.gamepadRumble)}), [this] {
                m_settings.gamepadRumble += .25f;
                if (m_settings.gamepadRumble > 1.001f)
                    m_settings.gamepadRumble = 0.0f;
                m_onChanged(); refreshButtons();
            });
        m_buttons.emplace_back(m_localization.text("settings.controller_reset"), [this] {
            m_settings.resetGamepadBindings(); m_onChanged(); refreshButtons();
        });
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back_to_bindings"), [this] {
            showPage(SettingsPage::KeyBindings);
        });
    } else if (m_page == SettingsPage::Touch) {
        touchButtons();
        const char* modeKey = m_settings.controlMode == ControlMode::Auto ? "settings.touch_mode_auto" :
            m_settings.controlMode == ControlMode::KeyboardMouse ? "settings.touch_mode_keyboard" : "settings.touch_mode_touch";
        m_buttons.emplace_back(m_localization.format("settings.touch_mode",{m_localization.text(modeKey)}),[this]{
            m_settings.controlMode=static_cast<ControlMode>((static_cast<int>(m_settings.controlMode)+1)%3);m_onChanged();refreshButtons();});
        std::ostringstream sensitivity;sensitivity<<std::fixed<<std::setprecision(2)<<m_settings.touchSensitivity;
        m_buttons.emplace_back(m_localization.format("settings.touch_sensitivity",{sensitivity.str()}),[this]{
            m_settings.touchSensitivity+=.25f;if(m_settings.touchSensitivity>3.001f)m_settings.touchSensitivity=.5f;m_onChanged();refreshButtons();});
        m_buttons.emplace_back(m_localization.format("settings.touch_size",{std::to_string(static_cast<int>(m_settings.touchControlSize*100))}),[this]{
            constexpr float values[]={.75f,1,1.25f,1.5f};auto it=std::find(std::begin(values),std::end(values),m_settings.touchControlSize);
            m_settings.touchControlSize=values[(it==std::end(values)?0:(it-std::begin(values)+1)%4)];m_onChanged();refreshButtons();});
        m_buttons.emplace_back(m_localization.format("settings.touch_opacity",{std::to_string(static_cast<int>(m_settings.touchControlOpacity*100))}),[this]{
            constexpr float values[]={.35f,.5f,.65f,.8f,1};auto it=std::find(std::begin(values),std::end(values),m_settings.touchControlOpacity);
            m_settings.touchControlOpacity=values[(it==std::end(values)?0:(it-std::begin(values)+1)%5)];m_onChanged();refreshButtons();});
        m_buttons.emplace_back(m_localization.format("settings.touch_layout",{m_localization.text(m_settings.touchLeftHanded?"settings.touch_left":"settings.touch_right")}),[this]{
            m_settings.touchLeftHanded=!m_settings.touchLeftHanded;m_onChanged();refreshButtons();});
        m_backButton = static_cast<int>(m_buttons.size());
        m_buttons.emplace_back(m_localization.text("settings.back_to_bindings"),[this]{showPage(SettingsPage::KeyBindings);});
    }
    if (preserve && previous.size()==m_buttons.size())
        for (size_t i=0;i<m_buttons.size();++i) m_buttons[i].inheritFeedback(previous[i]);
    m_selectedIdx = std::clamp(m_selectedIdx, 0, std::max(0, static_cast<int>(m_buttons.size()) - 1));
    if (!m_buttons.empty()) m_buttons[static_cast<size_t>(m_selectedIdx)].setSelected(true);
}

void SettingsMenu::assignBinding(InputBinding binding) {
    if (m_captureAction < 0 || (m_chord && !m_modifier)) return;
    binding.modifier = m_modifier;
    m_keyCandidate = binding;
    changeBinding(m_settings.bindings, binding, 0);
}
void SettingsMenu::assignGamepadBinding(GamepadBinding binding) {
    if (m_captureAction < 0) return;
    if (m_chord && !m_modifier) {
        if (binding.type == GamepadBindingType::Button) m_modifier = binding.code + 1;
        return;
    }
    if (m_modifier && binding.type == GamepadBindingType::Button && m_modifier == binding.code + 1) return;
    binding.modifier = m_modifier;
    m_padCandidate = binding;
    changeBinding(m_settings.gamepadBindings, binding, 0);
}

void SettingsMenu::onGamepadBinding(GamepadBinding binding) {
    assignGamepadBinding(binding);
}

void SettingsMenu::render(UIRenderer& ui, int width, int height) {
    if (m_page == SettingsPage::EnhancedVisuals && m_giStatus) {
        const auto status = m_giStatus();
        if (status.availability != m_displayedGiStatus.availability ||
            status.active != m_displayedGiStatus.active)
            refreshButtons();
    }
    const auto glass = drawBackdrop(ui,float(width),float(height),m_backdrop);
    if (m_arrange) {
        m_width = width;
        m_height = height;
        for (int i = 0; i < int(m_settings.widgets.size()); ++i) {
            const auto& w = m_settings.widgets[i];
            auto rect = widgetRect(w, width, height);
            UiTheme::button(ui, rect.x, rect.y, rect.w, rect.h, m_localization.actionName(w.action),
                            i == m_widget ? UiTheme::WidgetState::Pressed : UiTheme::WidgetState::Normal,
                            false, 0, 1.f);
        }
        UiTheme::textWithShadow(ui, m_localization.text("controls.move"), 12, 12, 1.4f, UiTheme::TEXT_TITLE,
                                1.f, 1.f, -1.f);
        return;
    }
    const std::string title = m_device>=0 ? m_localization.text("controls.profiles") :
        m_detail>=0 ? m_localization.actionName(InputAction(m_detail)) :
        m_page == SettingsPage::Quality && m_settings.graphicsPreset == GraphicsPreset::Custom
        ? m_localization.format("settings.visual_quality", {m_localization.text("settings.visual_custom")})
        : m_localization.text(
        m_page == SettingsPage::KeyboardMouse ? "settings.keyboard_mouse_title" :
        m_page == SettingsPage::Controller ? "settings.controller_title" :
        m_page == SettingsPage::Lod ? "settings.lod_title" :
        m_page == SettingsPage::EnhancedVisuals ? "settings.enhanced_title" :
        m_page == SettingsPage::Audio ? "settings.audio_title" :
        m_page == SettingsPage::Video ? "settings.video_title" :
        m_page == SettingsPage::Quality ? "settings.quality_title" :
        m_page == SettingsPage::KeyBindings ? "settings.key_bindings_title" :
        m_page == SettingsPage::Touch ? "settings.touch_title" : "settings.title");
    const int columns=width<440?1:2;
    const size_t contentCount=m_buttons.size()-(m_backButton>=0?1:0);
    const int rows=static_cast<int>((contentCount+columns-1)/columns);
    const bool hasHelp = m_page == SettingsPage::KeyboardMouse ||
                         m_page == SettingsPage::Controller ||
                         m_page == SettingsPage::Lod;
    const UiMenuFooter footer(width, height);
    const float panelW=std::min(m_page == SettingsPage::Quality ? 1000.0f : 640.0f,width-16.0f);
    const float panelH=std::min(height-footer.contentBottom-6.0f,
        m_page == SettingsPage::Quality ? static_cast<float>(height) : rows*49.0f+88.0f+(hasHelp?26.0f:0.0f));
    const float panelY=std::max(footer.contentBottom,(height-panelH)*.5f+14.f);
    UiTheme::panel(ui,(width-panelW)*.5f,panelY,panelW,panelH);
    const float titleScale=UiTheme::fittedScale(ui,title,2.4f,panelW-36.0f);
    const auto titleSize = ui.measureText(title,titleScale);
    const float titleY=panelY+panelH-
        (height<300 && m_page!=SettingsPage::Quality ? 34.0f : 54.0f);
    UiTheme::textWithShadow(ui, title, (width - titleSize.x) * .5f, titleY,
                            titleScale, UiTheme::TEXT_TITLE, 1.0f, 2.0f, -2.0f);
    if (m_page == SettingsPage::Quality) {
        renderQualityTable(ui, width, height, titleY);
        renderFooter(ui, m_buttons[static_cast<size_t>(m_backButton)], width, height);
        return;
    }
    const bool standaloneBack = m_backButton >= 0 &&
        m_backButton + 1 == static_cast<int>(m_buttons.size());
    const SettingsButtonLayout layout = settingsButtonLayout(
        static_cast<float>(width), titleY, m_buttons.size(), hasHelp,
        standaloneBack);
    if (hasHelp) {
        const std::string help = m_conflict>=0 ? m_localization.text("controls.conflict") :
            m_captureAction>=0 ? m_localization.text("settings.capture") : m_localization.text(
            m_page == SettingsPage::Lod
                ? (m_lodWarningPending ? "settings.lod_warning" :
                   m_lodDistanceInvalid ? "settings.lod_distance_invalid" :
                                          "settings.lod_help")
                : m_page == SettingsPage::Controller
                    ? "settings.controller_help" : "settings.controls_help");
        const float helpScale=UiTheme::fittedScale(ui,help,1.0f,panelW-36.0f);
        const auto helpSize = ui.measureText(help, helpScale);
        UiTheme::textWithShadow(ui, help, (width - helpSize.x) * .5f,
                                layout.helpY,helpScale,UiTheme::TEXT_DIM);
    }
    if (m_layoutColumns!=layout.columns || m_visibleRows!=static_cast<int>(layout.visibleRows))
        m_layoutSelection=-1;
    m_layoutColumns=layout.columns;
    m_totalRows=static_cast<int>(layout.rowCount);
    m_visibleRows=static_cast<int>(layout.visibleRows);
    if (m_layoutSelection!=m_selectedIdx) {
        if (m_selectedIdx != m_backButton) {
            const int selectedRow=m_selectedIdx/layout.columns;
            if (selectedRow<m_rowOffset) m_rowOffset=selectedRow;
            if (selectedRow>=m_rowOffset+m_visibleRows)
                m_rowOffset=selectedRow-m_visibleRows+1;
        }
        m_layoutSelection=m_selectedIdx;
    }
    m_rowOffset=std::clamp(m_rowOffset,0,std::max(0,m_totalRows-m_visibleRows));
    for (size_t i=0;i<m_buttons.size();++i) {
        if (static_cast<int>(i) == m_backButton) {
            renderFooter(ui, m_buttons[i], width, height);
            continue;
        }
        // The general page centers its last action independently of the footer.
        const auto position=settingsButtonPosition(layout,i,
            m_page==SettingsPage::General ? contentCount : m_buttons.size(),false,m_rowOffset);
        const bool visible=position.y>=footer.contentBottom &&
            position.y+layout.buttonHeight<=layout.firstButtonY+layout.buttonHeight+.1f;
        m_buttons[i].setPosition(visible?position.x:-10000,visible?position.y:-10000);
        m_buttons[i].setSize(visible?layout.buttonWidth:0,visible?layout.buttonHeight:0);
        const bool slider=static_cast<int>(i)==m_frameRateButton||
            std::find(m_volumeButtons.begin(),m_volumeButtons.end(),static_cast<int>(i))!=m_volumeButtons.end();
        m_buttons[i].setBottomInset(slider?10.0f:0.0f);
        prepareButton(m_buttons[i]);
        if (visible) m_buttons[i].render(ui);
    }
    if (m_totalRows>m_visibleRows)
        UiTheme::scrollBar(ui,width-10.0f,footer.contentBottom,4,
            layout.firstButtonY+layout.buttonHeight-footer.contentBottom,m_rowOffset,m_visibleRows,m_totalRows);
    if (m_frameRateButton >= 0 &&
        m_frameRateButton < static_cast<int>(m_buttons.size()) &&
        m_buttons[static_cast<size_t>(m_frameRateButton)].height()>0) {
        const Button& slider = m_buttons[static_cast<size_t>(m_frameRateButton)];
        const float left = slider.x() + 12.0f;
        const float width = std::max(1.0f, slider.width() - 24.0f);
        const float trackY = slider.y() + 3.0f;
        const float filled = width * frameRateSliderFraction(m_settings.frameRateLimit);
        UiTheme::progressBar(ui, left, trackY, width, 8.0f,
                             frameRateSliderFraction(m_settings.frameRateLimit),
                             UiTheme::ACCENT);
        UiTheme::beveledBody(ui, left + filled - 3.0f, trackY - 2.0f, 8.0f,
                             12.0f, UiTheme::BUTTON_HOVER, false);
    }
    for (size_t index = 0; index < m_volumeButtons.size(); ++index) {
        const int buttonIndex = m_volumeButtons[index];
        if (buttonIndex < 0 || buttonIndex >= static_cast<int>(m_buttons.size()))
            continue;
        const Button& slider = m_buttons[static_cast<size_t>(buttonIndex)];
        if (slider.height()<=0) continue;
        const float left = slider.x() + 12.0f;
        const float width = std::max(1.0f, slider.width() - 24.0f);
        const float trackY = slider.y() + 3.0f;
        const float fraction = volumeSliderFraction(
            index == 0 ? m_settings.masterVolume :
            index == 1 ? m_settings.musicVolume :
            index == 2 ? m_settings.weatherVolume :
                         m_settings.soundEffectsVolume);
        UiTheme::progressBar(ui, left, trackY, width, 8.0f, fraction,
                             UiTheme::ACCENT);
        UiTheme::beveledBody(ui, left + width * fraction - 3.0f,
                             trackY - 2.0f, 8.0f, 12.0f,
                             UiTheme::BUTTON_HOVER, false);
    }
}

void SettingsMenu::renderQualityTable(UIRenderer& ui, int width, int height, float titleY) {
    struct Row { std::string label; std::array<std::string, 5> values; };
    static constexpr const char* keys[] = {
        "settings.quality_msaa", "settings.quality_normals", "settings.smooth_lighting",
        "settings.shadows", "settings.transparent_leaves", "settings.clouds",
        "settings.quality_cirrus", "settings.quality_cloud_shadows", "settings.enhanced_bloom",
        "settings.quality_actors", "settings.quality_water_depth",
        "settings.quality_screen_ao", "settings.enhanced_shafts", "settings.enhanced_reflections",
        "settings.enhanced_atmosphere", "settings.enhanced_material", "settings.enhanced_particles",
        "settings.gi_enabled", "settings.gi_distance", "settings.gi_temporal"};
    std::array<Row, std::size(keys)> rows;
    for (size_t r = 0; r < rows.size(); ++r)
        rows[r].label = m_localization.format(keys[r], {""});
    const auto enabled = [this](bool value) { return m_localization.text(value ? "common.on" : "common.off"); };
    static constexpr const char* shadows[] = {"common.off", "settings.shadow_low",
        "settings.shadow_medium", "settings.shadow_high"};
    // Use the same preset application and effective feature gates as gameplay.
    // The live Custom configuration is left untouched when opening this page.
    for (size_t i = 0; i < VISUAL_QUALITY_ORDER.size(); ++i) {
        ClientSettings preset = m_settings;
        preset.applyGraphicsPreset(presetForVisualQuality(VISUAL_QUALITY_ORDER[i]));
        const auto visual = visualQualityConfig(preset.visualQuality);
        const auto enhanced = enhancedVisualConfig(preset.visualQuality, preset.enhancedVisual);
        const auto gi = voxelGiConfig(preset.visualQuality, preset.enhancedVisual);
        const std::array<std::string, std::size(keys)> values{{
            std::to_string(visual.sceneSamples) + "x", enabled(visual.materialNormals),
            enabled(preset.smoothLighting), m_localization.text(shadows[static_cast<int>(preset.shadowQuality)]),
            enabled(preset.transparentLeaves), enabled(preset.renderClouds && visual.voxelClouds),
            enabled(preset.renderClouds && visual.cirrusClouds),
            enabled(preset.renderClouds && visual.cloudShadowSamples > 0),
            enabled(visual.bloomLevels > 0 || enhanced.bloomLevels > 0),
            actorShadowBudget(preset.visualQuality).resolution>0
                ? std::to_string(int(actorShadowBudget(preset.visualQuality).distance)) : enabled(false),
            enabled(enhanced.usesScreenSpaceReflections()), enabled(enhanced.aoDirections > 0),
            enabled(enhanced.lightShaftSamples > 0), enabled(enhanced.reflectionSteps > 0),
            enabled(enhanced.atmosphereStrength > 0), enabled(enhanced.materialMotionStrength > 0),
            enabled(enhanced.ambientParticlesPerSecond > 0), enabled(gi.enabled),
            gi.enabled ? std::to_string(preset.enhancedVisual.gi.distance) : "-",
            gi.enabled ? std::to_string(preset.enhancedVisual.gi.temporalStability) + "%" : "-"}};
        for (size_t r = 0; r < rows.size(); ++r) rows[r].values[i] = values[r];
    }
    const UiMenuFooter footer(width, height);
    const float tableW = std::min(968.0f, width - 40.0f), x = (width - tableW) * .5f;
    const float labelW = tableW * .30f, cellW = (tableW - labelW) / 5;
    const float headerH = height < 300 ? 26.0f : 36.0f;
    const float headerY = titleY - headerH - 10;
    const float top = headerY - 4, bottom = footer.contentBottom;
    m_totalRows = static_cast<int>(rows.size());
    const float rowH = std::clamp((top-bottom-12.f)/m_totalRows,23.f,28.f);
    m_visibleRows = std::clamp(static_cast<int>((top - bottom) / rowH), 1, m_totalRows);
    m_rowOffset = std::clamp(m_rowOffset, 0, m_totalRows - m_visibleRows);
    const auto feature = m_localization.text("settings.quality_feature");
    UiTheme::textWithShadow(ui, feature, x + 4, headerY + 6,
        UiTheme::fittedScale(ui, feature, 1.1f, labelW - 8), UiTheme::TEXT_DIM);
    for (size_t i = 0; i < VISUAL_QUALITY_ORDER.size(); ++i) {
        auto& button = m_buttons[i];
        button.setPosition(x + labelW + i * cellW + 2, headerY);
        button.setSize(cellW - 4, headerH);
        prepareButton(button); button.render(ui);
    }
    for (int r = 0; r < m_visibleRows; ++r) {
        const auto& row = rows[static_cast<size_t>(r + m_rowOffset)];
        const float y = top - (r + 1) * rowH;
        if (r % 2 == 0) UiTheme::rect(ui, x, y, tableW, rowH, ui.menuGlass() ?
            UiTheme::withAlpha(UiTheme::PANEL,.34f) : UiTheme::PANEL);
        UiTheme::textWithShadow(ui, row.label, x + 4, y + 4,
            UiTheme::fittedScale(ui, row.label, 1.1f, labelW - 8), UiTheme::TEXT);
        for (size_t c = 0; c < VISUAL_QUALITY_ORDER.size(); ++c) {
            const auto& value = row.values[c];
            const float scale = UiTheme::fittedScale(ui, value, 1.1f, cellW - 8);
            const float cx = x + labelW + c * cellW;
            if (m_settings.graphicsPreset == presetForVisualQuality(VISUAL_QUALITY_ORDER[c]))
                UiTheme::rect(ui, cx, y, cellW, rowH, ui.menuGlass() ?
                    UiTheme::withAlpha(UiTheme::ACCENT_DIM,.31f) : UiTheme::ACCENT_DIM);
            UiTheme::textWithShadow(ui, value, cx + (cellW - ui.measureText(value, scale).x) * .5f,
                y + 4, scale, UiTheme::TEXT);
        }
    }
    const float tableBottom = top - m_visibleRows * rowH;
    for (int c = 0; c <= 5; ++c)
        UiTheme::rect(ui, x + labelW + c * cellW, tableBottom, 1,
            top - tableBottom, UiTheme::BORDER);
    UiTheme::rect(ui, x, top, tableW, 1, UiTheme::BORDER);
    if (m_totalRows > m_visibleRows)
        UiTheme::scrollBar(ui, x + tableW + 4, bottom, 4, top - bottom,
            m_rowOffset, m_visibleRows, m_totalRows);
}

void SettingsMenu::onKeyPress(int key, int mods) {
    if (m_arrange) {
        if (key == Key::Escape) m_arrange = false;
        return;
    }
    if (m_searching) {
        if (key == Key::Backspace) m_search.backspace();
        if (key == Key::Escape) m_search.setText("");
        if (key == Key::Enter || key == Key::Escape) m_searching = false;
        refreshButtons();
        return;
    }
    if (m_naming) {
        if (key == Key::Backspace) m_name.backspace();
        if (key == Key::Enter && !m_name.text().empty()) {
            if (m_device == 3)
                m_settings.groups[m_group].name = m_name.text();
            else
                m_settings.profiles[m_device][m_settings.active[m_device]].name = m_name.text();
            m_onChanged();
        }
        if (key == Key::Enter || key == Key::Escape) m_naming = false;
        refreshButtons();
        return;
    }
    navigationFocus();
    if (m_page == SettingsPage::Quality) {
        const int count = static_cast<int>(m_buttons.size());
        if (key == Key::Escape) showPage(SettingsPage::Video);
        else if (key == Key::Enter || key == Key::Space) activateSelected(m_buttons, m_selectedIdx);
        else if (key == Key::Tab) m_selectedIdx = (m_selectedIdx +
            ((mods & KeyModifier::Shift) ? count - 1 : 1)) % count;
        else if (key == Key::Left || key == Key::A) m_selectedIdx = (m_selectedIdx + count - 1) % count;
        else if (key == Key::Right || key == Key::D) m_selectedIdx = (m_selectedIdx + 1) % count;
        else if (key == Key::Up || key == Key::W || key == Key::Down || key == Key::S) {
            if (m_selectedIdx == m_backButton) m_selectedIdx = 0;
            else if (key == Key::Down || key == Key::S) {
                if (m_rowOffset < m_totalRows - m_visibleRows) onScroll(-1);
                else m_selectedIdx = m_backButton;
            } else if (m_rowOffset > 0) onScroll(1);
            else m_selectedIdx = m_backButton;
        }
        else if (key == Key::Home) m_rowOffset = 0;
        else if (key == Key::End) m_rowOffset = std::max(0, m_totalRows - m_visibleRows);
        for (size_t i = 0; i < m_buttons.size(); ++i)
            m_buttons[i].setSelected(static_cast<int>(i) == m_selectedIdx);
        return;
    }
    if (m_lodWarningPending && key == Key::Escape) {
        m_lodWarningPending = false;
        refreshButtons();
        return;
    }
    if (m_lodDistanceEditing) {
        const bool selecting = (mods & KeyModifier::Shift) != 0;
        const bool control = (mods & KeyModifier::Control) != 0;
        if (key == Key::Enter) commitLodDistanceEdit();
        else if (key == Key::Escape) {
            m_lodDistanceEditing = false; m_lodDistanceInvalid = false; refreshButtons();
        } else if (key == Key::Backspace) { m_lodDistanceText.backspace(); refreshButtons(); }
        else if (key == Key::Delete) { m_lodDistanceText.eraseForward(); refreshButtons(); }
        else if (key == Key::Left) { m_lodDistanceText.moveLeft(selecting); refreshButtons(); }
        else if (key == Key::Right) { m_lodDistanceText.moveRight(selecting); refreshButtons(); }
        else if (key == Key::Home) { m_lodDistanceText.moveHome(selecting); refreshButtons(); }
        else if (key == Key::End) { m_lodDistanceText.moveEnd(selecting); refreshButtons(); }
        else if (control && key == Key::A) { m_lodDistanceText.selectAll(); refreshButtons(); }
        return;
    }
    if (m_captureAction >= 0) {
        if (key == Key::Escape) { m_captureAction = -1; refreshButtons(); }
        else if(m_chord && m_page==SettingsPage::KeyboardMouse && key>=224 && key<=231)
            m_modifier|=1<<((key%4==0)?1:(key%4==1)?0:key%4);
        else if (key == Key::Backspace && inputActionCanUnbind(static_cast<InputAction>(m_captureAction))) {
            m_chord = false;
            m_modifier = 0;
            if (m_page == SettingsPage::Controller)
                assignGamepadBinding({});
            else
                assignBinding({});
        } else if (m_page != SettingsPage::Controller)
            assignBinding({InputDevice::Keyboard, key});
        return;
    }
    if (m_page == SettingsPage::Video && m_selectedIdx == m_frameRateButton &&
        (key == Key::Left || key == Key::Right)) {
        m_settings.frameRateLimit = std::clamp(
            m_settings.frameRateLimit + (key == Key::Right ? 1 : -1),
            ClientSettings::MIN_FRAME_RATE, ClientSettings::MAX_FRAME_RATE);
        m_onChanged();
        refreshButtons();
        return;
    }
    if (m_page == SettingsPage::Audio &&
        (key == Key::Left || key == Key::Right)) {
        const auto found = std::find(m_volumeButtons.begin(), m_volumeButtons.end(),
                                     m_selectedIdx);
        if (found != m_volumeButtons.end()) {
            adjustVolume(static_cast<size_t>(found - m_volumeButtons.begin()),
                         key == Key::Right ? 1 : -1);
            return;
        }
    }
    if (key==Key::Tab) {
        if (mods&KeyModifier::Shift) navigateUp(m_buttons,m_selectedIdx);
        else navigateDown(m_buttons,m_selectedIdx);
        return;
    }
    const auto selectNeighbor = [this](int columnDelta, int rowDelta) {
        if (m_buttons.empty()) return;
        m_buttons[static_cast<size_t>(m_selectedIdx)].setSelected(false);
        // Both columns lead down to the centered performance action.
        if (m_performanceButton>=0 && m_layoutColumns==2 && rowDelta>0 &&
            m_selectedIdx==m_performanceButton-1) {
            m_selectedIdx=m_performanceButton;
        } else {
            m_selectedIdx = settingsGridNeighbor(
                m_selectedIdx, m_buttons.size(), columnDelta, rowDelta,
                m_backButton >= 0 &&
                    m_backButton + 1 == static_cast<int>(m_buttons.size()),m_layoutColumns);
        }
        m_buttons[static_cast<size_t>(m_selectedIdx)].setSelected(true);
    };
    switch (key) {
        case Key::Up: case Key::W: selectNeighbor(0, -1); break;
        case Key::Down: case Key::S: selectNeighbor(0, 1); break;
        case Key::Left: case Key::A: selectNeighbor(-1, 0); break;
        case Key::Right: case Key::D: selectNeighbor(1, 0); break;
        case Key::Enter: case Key::Space: activateSelected(m_buttons, m_selectedIdx); break;
        case Key::Escape:
            if (m_detail >= 0 || m_device >= 0) {
                if (m_conflict >= 0)
                    m_conflict = -1;
                else
                    m_detail = m_device = -1;
                refreshButtons();
                break;
            }
            if (m_page != SettingsPage::General)
                showPage(settingsParentPage(m_page));
            else
                m_onBack();
            break;
        default: break;
    }
}

void SettingsMenu::onChar(unsigned int codepoint) {
    if (m_searching) {
        if (codepoint >= 32) {
            std::string value;
            appendUtf8(value, codepoint);
            m_search.insert(value);
            refreshButtons();
        }
        return;
    }
    if (m_naming) {
        if (codepoint >= 32) {
            std::string value;
            appendUtf8(value, codepoint);
            m_name.insert(value);
            refreshButtons();
        }
        return;
    }
    if (!m_lodDistanceEditing || codepoint < '0' || codepoint > '9') return;
    m_lodDistanceText.insert(std::string(1, static_cast<char>(codepoint)));
    m_lodDistanceInvalid = false;
    refreshButtons();
}

void SettingsMenu::beginLodDistanceEdit() {
    m_lodDistanceText.setText(std::to_string(m_settings.lodDistanceChunks));
    m_lodDistanceText.selectAll();
    m_lodDistanceEditing = true;
    m_lodDistanceInvalid = false;
    refreshButtons();
}

void SettingsMenu::commitLodDistanceEdit() {
    const std::optional<int> parsed = parseLodDistance(m_lodDistanceText.text());
    if (!parsed) {
        m_lodDistanceInvalid = true;
        refreshButtons();
        return;
    }
    const int value = *parsed;
    m_lodDistanceEditing = false;
    m_lodDistanceInvalid = false;
    if (lodDistanceNeedsWarning(value) &&
        value != m_settings.lodDistanceChunks) {
        m_pendingLodDistance = value;
        m_lodWarningPending = true;
        refreshButtons();
        return;
    }
    m_settings.lodDistanceChunks = value;
    m_onChanged();
    refreshButtons();
}

void SettingsMenu::onMouseMove(double x, double y) {
    if (m_arrange) {
        if (m_moving) {
            auto& w = m_settings.widgets[m_widget];
            w.x = std::clamp(float(x) / m_width, 0.f, 1.f);
            w.y = std::clamp(float(y) / m_height, 0.f, 1.f);
        }
        return;
    }
    pointerFocus(x,y);
    if (m_frameRateDragging) setFrameRateFromPointer(x);
    if (m_volumeDragging >= 0)
        setVolumeFromPointer(static_cast<size_t>(m_volumeDragging), x);
    for (auto& button : m_buttons)
        prepareButton(button);
}

void SettingsMenu::onMouseButton(int button, ButtonAction action, double x, double y) {
    if (m_arrange) {
        m_moving = true;
        onMouseMove(x, y);
        if (action == ButtonAction::Release) {
            m_moving = m_arrange = false;
            m_onChanged();
            refreshButtons();
        }
        return;
    }
    onMouseMove(x,y);
    if (m_captureAction >= 0 && action == ButtonAction::Press) {
        if (m_page == SettingsPage::KeyboardMouse)
            assignBinding({InputDevice::Mouse, button});
        return;
    }
    if (button != MouseButton::Left) return;
    for (size_t index = 0; index < m_volumeButtons.size(); ++index) {
        const int buttonIndex = m_volumeButtons[index];
        if (buttonIndex < 0 || buttonIndex >= static_cast<int>(m_buttons.size()))
            continue;
        Button& slider = m_buttons[static_cast<size_t>(buttonIndex)];
        if (action == ButtonAction::Press && slider.containsPoint(
                static_cast<float>(x), static_cast<float>(y))) {
            m_pressedButton = -1;
            m_volumeDragging = static_cast<int>(index);
            slider.setPressed(true);
            setVolumeFromPointer(index, x);
            return;
        }
        if (action == ButtonAction::Release &&
            m_volumeDragging == static_cast<int>(index)) {
            setVolumeFromPointer(index, x);
            slider.setPressed(false);
            m_volumeDragging = -1;
            return;
        }
    }
    if (m_frameRateButton >= 0 &&
        m_frameRateButton < static_cast<int>(m_buttons.size())) {
        Button& slider = m_buttons[static_cast<size_t>(m_frameRateButton)];
        if (action == ButtonAction::Press && slider.containsPoint(
                static_cast<float>(x), static_cast<float>(y))) {
            m_pressedButton = -1;
            m_frameRateDragging = true;
            slider.setPressed(true);
            setFrameRateFromPointer(x);
            return;
        }
        if (action == ButtonAction::Release && m_frameRateDragging) {
            setFrameRateFromPointer(x);
            slider.setPressed(false);
            m_frameRateDragging = false;
            m_onChanged();
            return;
        }
    }
    if (action == ButtonAction::Press) {
        m_pressedButton = -1;
        for (size_t i = 0; i < m_buttons.size(); ++i)
            if (m_buttons[i].containsPoint(static_cast<float>(x), static_cast<float>(y))) {
                m_pressedButton = static_cast<int>(i); m_buttons[i].setPressed(true); return;
            }
    } else if (action == ButtonAction::Release && m_pressedButton >= 0) {
        const int captured = m_pressedButton; m_pressedButton = -1;
        m_buttons[static_cast<size_t>(captured)].setPressed(false);
        if (m_buttons[static_cast<size_t>(captured)].containsPoint(
                static_cast<float>(x), static_cast<float>(y)))
            m_buttons[static_cast<size_t>(captured)].activate();
    }
}

bool SettingsMenu::capturesPointerDrag(double x, double y) const {
    if(m_arrange) return true;
    if (m_volumeDragging >= 0) return true;
    for (const int buttonIndex : m_volumeButtons)
        if (buttonIndex >= 0 && buttonIndex < static_cast<int>(m_buttons.size()) &&
            m_buttons[static_cast<size_t>(buttonIndex)].containsPoint(
                static_cast<float>(x), static_cast<float>(y))) return true;
    return m_frameRateButton >= 0 &&
        m_frameRateButton < static_cast<int>(m_buttons.size()) &&
        m_buttons[static_cast<size_t>(m_frameRateButton)].containsPoint(
            static_cast<float>(x), static_cast<float>(y));
}

void SettingsMenu::setFrameRateFromPointer(double x) {
    if (m_frameRateButton < 0 ||
        m_frameRateButton >= static_cast<int>(m_buttons.size())) return;
    Button& slider = m_buttons[static_cast<size_t>(m_frameRateButton)];
    constexpr float inset = 12.0f;
    m_settings.frameRateLimit = frameRateFromSlider(
        static_cast<float>(x), slider.x() + inset,
        std::max(1.0f, slider.width() - inset * 2.0f));
    slider.setLabel(frameRateLabel());
}

uint8_t& SettingsMenu::volumeSetting(size_t index) {
    switch (index) {
        case 0: return m_settings.masterVolume;
        case 1: return m_settings.musicVolume;
        case 2: return m_settings.weatherVolume;
        default: return m_settings.soundEffectsVolume;
    }
}

std::string SettingsMenu::volumeLabel(size_t index) const {
    static constexpr const char* keys[] = {
        "settings.master_volume", "settings.music_volume",
        "settings.weather_volume", "settings.sound_effects_volume"};
    const uint8_t value = index == 0 ? m_settings.masterVolume :
        index == 1 ? m_settings.musicVolume :
        index == 2 ? m_settings.weatherVolume : m_settings.soundEffectsVolume;
    return m_localization.format(keys[std::min<size_t>(index, 3)], {
        std::to_string(static_cast<int>(value))});
}

void SettingsMenu::adjustVolume(size_t index, int delta) {
    uint8_t& value = volumeSetting(index);
    value = static_cast<uint8_t>(std::clamp(static_cast<int>(value) + delta,
                                            0, 100));
    m_onChanged();
    refreshButtons();
}

void SettingsMenu::setVolumeFromPointer(size_t index, double x) {
    if (index >= m_volumeButtons.size()) return;
    const int buttonIndex = m_volumeButtons[index];
    if (buttonIndex < 0 || buttonIndex >= static_cast<int>(m_buttons.size())) return;
    Button& slider = m_buttons[static_cast<size_t>(buttonIndex)];
    constexpr float inset = 12.0f;
    uint8_t& value = volumeSetting(index);
    const uint8_t next = volumeFromSlider(static_cast<float>(x),
        slider.x() + inset, std::max(1.0f, slider.width() - inset * 2.0f));
    if (value == next) return;
    value = next;
    slider.setLabel(volumeLabel(index));
    m_onChanged();
}

void SettingsMenu::onScroll(double yOffset) {
    if (m_captureAction >= 0) {
        if (m_page == SettingsPage::KeyboardMouse)
            assignBinding({InputDevice::Wheel, yOffset > 0 ? 1 : -1});
        return;
    }
    if (yOffset==0) return;
    if (m_totalRows>m_visibleRows) {
        const int next=std::clamp(m_rowOffset+(yOffset<0?1:-1),0,m_totalRows-m_visibleRows);
        if (next!=m_rowOffset) { m_rowOffset=next;return; }
    }

}

void SettingsMenu::onPointerCancel() {
    m_pressedButton=-1;
    m_moving=false;
    m_frameRateDragging=false;
    m_volumeDragging=-1;
    cancelButtons(m_buttons);
}

namespace {
template <class B> std::string describe(const B& b, const Localization& lang) {
    if constexpr (requires { b.device; }) {
        std::string label;
        if (b.modifier & 1) label += "Shift+";
        if (b.modifier & 2) label += "Ctrl+";
        if (b.modifier & 4) label += "Alt+";
        if (b.modifier & 8) label += "Super+";
        return label + lang.bindingName(b);
    } else
        return (b.modifier ? gamepadBindingName({GamepadBindingType::Button, b.modifier - 1}) + " + " : "") +
               gamepadBindingName(b);
}
template <class B> bool emptyKey(const B& key) {
    if constexpr (requires { key.device; })
        return key.device == InputDevice::None;
    else
        return key.type == GamepadBindingType::None;
}
} // namespace

void SettingsMenu::bindingList() {
    m_buttons.emplace_back(
        m_localization.text("controls.search") + "  " + m_search.text() + (m_searching ? "_" : ""), [this] {
            m_searching = !m_searching;
            m_search.selectAll();
            refreshButtons();
        });
    const char* contexts[]={"settings.key_bindings","controls.game","action.7","controls.menu","action.8"};
    m_buttons.emplace_back(m_localization.text(contexts[m_contextFilter+1]),[this]{
        m_contextFilter=(m_contextFilter+2)%5-1;
        m_rowOffset=0;
        refreshButtons();
    });
    auto lower = [](std::string str) {
        for (char& c : str)
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return str;
    };
    auto build = [&](const auto& table) {
        for (int i = 0; i < int(INPUT_ACTION_COUNT); ++i) {
            const auto a = InputAction(i);
            if(m_contextFilter>=0&&int(contextFor(a))!=m_contextFilter) continue;
            const auto& b = effectiveBinding(table, a);
            auto label = m_localization.actionName(a) + "  " + describe(b, m_localization);
            if (!b.more.empty()) label += " / " + describe(b.more.front(), m_localization);
            if (b.more.size() > 1) label += " +" + std::to_string(b.more.size() - 1);
            std::string searchable = label;
            for (const auto& extra : b.more)
                searchable += " " + describe(extra, m_localization);
            if (lower(searchable).find(lower(m_search.text())) == std::string::npos) continue;
            m_buttons.emplace_back(label, [this, i] {
                m_searching = false;
                m_detail = i;
                m_selectedIdx = m_rowOffset = 0;
                refreshButtons();
            });
        }
    };
    if (m_page == SettingsPage::Controller)
        build(m_settings.gamepadBindings);
    else
        build(m_settings.bindings);
}

template <class B> void SettingsMenu::changeBinding(BindingTable<B>& table, B candidate, int choice) {
    m_captureAction = -1;
    const auto a = InputAction(m_detail);
    auto next = table;
    auto& target = next[m_detail];
    target = effectiveBinding(table, a);
    target.overridden = a != inheritedAction(a);
    auto previous = m_slot == 0 ? target : m_slot <= int(target.more.size()) ? target.more[m_slot - 1] : B{};
    previous.more.clear();
    auto update = [](B& primary, int slot, B value) {
        if (slot == 0) {
            if (emptyKey(value) && !primary.more.empty()) {
                value = primary.more.front();
                primary.more.erase(primary.more.begin());
            }
            value.more = std::move(primary.more);
            value.overridden = primary.overridden;
            primary = std::move(value);
        } else if (slot <= int(primary.more.size())) {
            if (emptyKey(value))
                primary.more.erase(primary.more.begin() + slot - 1);
            else
                primary.more[slot - 1] = value;
        } else if (!emptyKey(value))
            primary.more.push_back(value);
    };
    if (emptyKey(target) || choice == 3) m_slot = 0;
    if (choice != 4 && choice != 3) update(target, m_slot, candidate);
    if (choice == 3) {
        target = {};
        m_slot = 0;
        if constexpr (requires { candidate.type; })
            m_padCandidate = effectiveBinding(next, a);
        else
            m_keyCandidate = effectiveBinding(next, a);
    }
    m_conflict = -1;
    for (size_t i = 0; i < table.size(); ++i) {
        const auto lhs = InputAction(i);
        const auto& first = effectiveBinding(next, lhs);
        if (!inputActionCanUnbind(lhs) && emptyKey(first)) {
            m_conflict = int(i);
            break;
        }
        for (size_t j = 0; j <= i; ++j) {
            const auto rhs = InputAction(j);
            if (contextFor(lhs) != contextFor(rhs) && rhs != InputAction::Fullscreen &&
                lhs != InputAction::Fullscreen)
                continue;
            const auto& second = effectiveBinding(next, rhs);
            for (size_t x = 0; x <= first.more.size(); ++x)
                for (size_t y = 0; y <= second.more.size(); ++y) {
                    if (i == j && y >= x) continue;
                    const auto& one = x ? first.more[x - 1] : first;
                    const auto& two = y ? second.more[y - 1] : second;
                    if (emptyKey(one) || emptyKey(two)) continue;
                    if constexpr (requires { one.type; }) {
                        auto unsafe = [](InputAction id, const auto& key, const auto& combination) {
                            return combination.modifier && key.type == GamepadBindingType::Button &&
                                   combination.modifier == key.code + 1 &&
                                   (id <= InputAction::Sprint || id == InputAction::Attack ||
                                    id == InputAction::Use);
                        };
                        if (unsafe(lhs, one, two) || unsafe(rhs, two, one)) {
                            m_conflict = m_detail;
                            refreshButtons();
                            return;
                        }
                    }
                    if (!(one == two)) continue;
                    const bool left = lhs == a || (inheritedAction(lhs) == a && !next[i].overridden);
                    const int other = int(left ? j : i);
                    if ((choice == 1 || choice == 2) && other != m_detail && i != j) {
                        auto& dest = next[other];
                        dest = effectiveBinding(next, InputAction(other));
                        dest.overridden = inheritedAction(InputAction(other)) != InputAction(other);
                        update(dest, int(left ? y : x), choice == 2 ? previous : B{});
                        // Validate the entire proposed swap before publishing either side.
                        changeBinding(next, candidate, 4);
                        return;
                    }
                    m_conflict = other;
                    refreshButtons();
                    return;
                }
        }
    }
    if (m_conflict < 0) {
        if constexpr (requires { candidate.type; })
            m_settings.gamepadBindings = std::move(next);
        else
            m_settings.bindings = std::move(next);
        m_onChanged();
    }
    refreshButtons();
}

void SettingsMenu::editBindings() {
    auto text = [&](const char* id) { return m_localization.text(id); };
    const auto a = InputAction(m_detail);
    const auto name = m_localization.actionName(a);
    auto resolve = [this](int choice) {
        if (m_page == SettingsPage::Controller)
            changeBinding(m_settings.gamepadBindings, m_padCandidate, choice);
        else
            changeBinding(m_settings.bindings, m_keyCandidate, choice);
    };
    if (m_conflict >= 0) {
        const auto input = m_page == SettingsPage::Controller ? describe(m_padCandidate, m_localization)
                                                              : describe(m_keyCandidate, m_localization);
        m_buttons.emplace_back(m_localization.text("controls.conflict") + " / " + input, [] {});
        m_buttons.emplace_back(name + " / " + m_localization.actionName(InputAction(m_conflict)), [] {});
        if (m_conflict != m_detail) {
            m_buttons.emplace_back(text("controls.replace"), [resolve] { resolve(1); });
            m_buttons.emplace_back(text("controls.swap"), [resolve] { resolve(2); });
        }
    } else {
        auto build = [&](const auto& table) {
            const auto& primary = effectiveBinding(table, a);
            int slot = 0;
            eachBinding(primary, [&](const auto& key) {
                int n = slot++;
                auto label = m_captureAction >= 0 && m_slot == n ? text("settings.capture")
                                                                 : describe(key, m_localization);
                m_buttons.emplace_back(name + " / " + label, [this, n] {
                    m_slot = n;
                    m_modifier = 0;
                    m_chord = false;
                    m_captureAction = m_detail;
                    refreshButtons();
                });
                if (!emptyKey(key) && (inputActionCanUnbind(a) || !primary.more.empty()))
                    m_buttons.emplace_back("- " + label, [this, n] {
                        m_slot = n;
                        m_modifier = 0;
                        m_chord = false;
                        m_captureAction = m_detail;
                        if (m_page == SettingsPage::Controller)
                            assignGamepadBinding({});
                        else
                            assignBinding({});
                    });
            });
            for (bool chord : {false, true})
                m_buttons.emplace_back(m_captureAction >= 0 && m_slot == slot && chord == m_chord
                                           ? text("settings.capture")
                                           : text(chord ? "controls.chord" : "controls.add"),
                                       [this, slot, chord] {
                                           m_modifier = 0;
                                           m_chord = chord;
                                           m_slot = slot;
                                           m_captureAction = m_detail;
                                           refreshButtons();
                                       });
            if (inheritedAction(a) != a)
                m_buttons.emplace_back(
                    text(table[m_detail].overridden ? "controls.inherit" : "controls.linked"),
                    [resolve] { resolve(3); });
        };
        if (m_page == SettingsPage::Controller)
            build(m_settings.gamepadBindings);
        else
            build(m_settings.bindings);
    }
    const int device = m_page == SettingsPage::Controller ? 1 : 0;
    for (const auto& group : m_settings.groups)
        if (group.slots[device] == m_settings.active[device])
            m_buttons.emplace_back(text("controls.linked") + " / " + group.name, [] {});
    m_backButton = int(m_buttons.size());
    m_buttons.emplace_back(text("common.back"), [this] { onKeyPress(Key::Escape); });
}

void SettingsMenu::profileButtons() {
    auto label = [&](const char* key) { return m_localization.text(key); };
    const char* devices[] = {"settings.keyboard_mouse", "settings.controller", "settings.touch_controls",
                             "controls.group"};
    auto commit = [this] {
        m_onChanged();
        refreshButtons();
    };
    auto& config = m_settings;
    auto& groups = config.groups;
    if (m_naming) {
        m_buttons.emplace_back(m_name.text() + "_", [] {});
        m_buttons.emplace_back(label("controls.save"), [this] { onKeyPress(Key::Enter); });
    } else {
        for (int i = 0; i < 4; ++i)
            m_buttons.emplace_back((m_device == i ? "* " : "") + label(devices[i]), [this, i] {
                m_device = i;
                refreshButtons();
            });
        const int d = m_device;
        const bool bundle = d == 3;
        if (bundle) {
            for (size_t i = 0; i < groups.size(); ++i) {
                m_buttons.emplace_back((m_group == int(i) ? "* " : "") + groups[i].name, [this, i, commit] {
                    auto next = m_settings;
                    for (int k = 0; k < 3; ++k)
                        if (!next.selectProfile(k, next.groups[i].slots[k])) return;
                    m_settings = std::move(next);
                    m_group = int(i);
                    commit();
                });
            }
        } else {
            auto& list = config.profiles[d];
            for (size_t i = 0; i < list.size(); ++i)
                m_buttons.emplace_back((config.active[d] == i ? "* " : "") + list[i].name,
                                       [this, d, i, commit] {
                                           if (m_settings.selectProfile(d, i)) {
                                               m_group = -1;
                                               commit();
                                           }
                                       });
            for (const auto& g : groups)
                if (g.slots[d] == config.active[d])
                    m_buttons.emplace_back(label("controls.linked") + " / " + g.name, [] {});
        }
        auto create = [this, d, commit](bool copy) {
            auto& c = m_settings;
            if (d == 3) {
                auto slots = copy && m_group >= 0 ? c.groups[m_group].slots : c.active;
                m_group = int(c.groups.size());
                c.groups.push_back({"#" + std::to_string(m_group + 1), slots});
            } else {
                auto& list = c.profiles[d];
                list.push_back({"#" + std::to_string(list.size() + 1),
                                copy ? c.snapshot(d) : ClientSettings{}.snapshot(d)});
                c.selectProfile(d, list.size() - 1);
                if (m_group >= 0 && copy)
                    c.groups[m_group].slots[d] = c.active[d];
                else
                    m_group = -1;
            }
            commit();
        };
        m_buttons.emplace_back(label("controls.new"), [create] { create(false); });
        if (!bundle || m_group >= 0) {
            m_buttons.emplace_back(label("controls.copy"), [create] { create(true); });
            m_buttons.emplace_back(label("controls.rename"), [this, d] {
                m_name.setText(d == 3 ? m_settings.groups[m_group].name
                                      : m_settings.profiles[d][m_settings.active[d]].name);
                m_name.selectAll();
                m_naming = true;
                refreshButtons();
            });
            m_buttons.emplace_back(label("settings.reset"), [this, d, commit] {
                if (d == 3) {
                    for (int k = 0; k < 3; ++k)
                        m_settings.restore(k, ClientSettings{}.snapshot(k));
                } else
                    m_settings.restore(d, ClientSettings{}.snapshot(d));
                commit();
            });
            bool used = false;
            if (!bundle)
                for (const auto& g : groups)
                    used |= g.slots[d] == config.active[d];
            if (bundle || (!used && config.profiles[d].size() > 1))
                m_buttons.emplace_back(label("controls.delete"), [this, d, commit] {
                    auto& c = m_settings;
                    if (d == 3)
                        c.groups.erase(c.groups.begin() + m_group);
                    else {
                        auto index = c.active[d];
                        if (!c.selectProfile(d, index ? 0 : 1)) return;
                        c.profiles[d].erase(c.profiles[d].begin() + index);
                        c.active[d] = 0;
                        for (auto& g : c.groups)
                            if (g.slots[d] > index) --g.slots[d];
                    }
                    m_group = -1;
                    commit();
                });
        }
    }
    m_backButton = int(m_buttons.size());
    m_buttons.emplace_back(label("common.back"), [this] { onKeyPress(Key::Escape); });
}

void SettingsMenu::touchButtons() {
    auto& items = m_settings.widgets;
    for(const auto& group:m_settings.groups)
        if(group.slots[2]==m_settings.active[2])
            m_buttons.emplace_back(m_localization.text("controls.linked")+" / "+group.name,[]{});
    auto text = [this](const char* key) { return m_localization.text(key); };
    auto commit = [this] {
        m_settings.customTouch = true;
        m_onChanged();
        refreshButtons();
    };
    auto preset = [this](bool left) {
        auto& c = m_settings;
        c.touchLeftHanded = left;
        c.widgets.clear();
        auto add = [&](float x, float y, InputAction action) {
            c.widgets.push_back({left ? 1 - x : x, y, .11f, c.touchControlOpacity, action, 0});
        };
        add(.92f, .43f, InputAction::Jump);
        add(.92f, .27f, InputAction::Sneak);
        add(.82f, .43f, InputAction::Attack);
        add(.82f, .27f, InputAction::Use);
        add(.18f, .88f, InputAction::Inventory);
        add(.42f, .88f, InputAction::Command);
        add(.55f, .88f, InputAction::Perspective);
        m_widget = 0;
    };
    for (bool left : {false, true})
        m_buttons.emplace_back(text(left ? "settings.touch_left" : "settings.touch_right"),
                               [preset, left, commit] {
                                   preset(left);
                                   commit();
                               });
    m_buttons.emplace_back(text("controls.add"), [this, preset, commit] {
        if (m_settings.widgets.empty()) preset(m_settings.touchLeftHanded);
        m_widget = int(m_settings.widgets.size());
        m_settings.widgets.emplace_back();
        commit();
    });
    m_buttons.emplace_back(text("settings.reset"), [this] {
        m_settings.widgets.clear();
        m_settings.customTouch = false;
        m_widget = -1;
        m_onChanged();
        refreshButtons();
    });
    if (items.empty()) return;
    m_widget = std::clamp(m_widget, 0, int(items.size() - 1));
    const auto w = items[m_widget];
    m_buttons.emplace_back("#" + std::to_string(m_widget + 1) + " / " + std::to_string(items.size()), [this] {
        m_widget = (m_widget + 1) % int(m_settings.widgets.size());
        refreshButtons();
    });
    m_buttons.emplace_back(m_localization.actionName(w.action), [this, commit] {
        auto& item = m_settings.widgets[m_widget];
        item.action = InputAction((int(item.action) + 1) % int(InputAction::MenuUp));
        commit();
    });
    m_buttons.emplace_back(text("controls.move"), [this] { m_arrange = true; });
    m_buttons.emplace_back(text("controls.delete"), [this, commit] {
        m_settings.widgets.erase(m_settings.widgets.begin() + m_widget);
        commit();
    });
    m_buttons.emplace_back(m_localization.format("settings.touch_size", {std::to_string(int(w.size * 100))}),
                           [this, commit] {
                               auto& v = m_settings.widgets[m_widget].size;
                               v = v >= .29f ? .06f : v + .03f;
                               commit();
                           });
    m_buttons.emplace_back(
        m_localization.format("settings.touch_opacity", {std::to_string(int(w.opacity * 100))}),
        [this, commit] {
            auto& v = m_settings.widgets[m_widget].opacity;
            v = v > .94f ? 0.f : v + .1f;
            commit();
        });
    for (int i = 0; i < int(items.size()); ++i)
        m_buttons.emplace_back("#" + std::to_string(i + 1) + " " + m_localization.actionName(items[i].action),
                               [this, i] {
                                   m_widget = i;
                                   refreshButtons();
                               });
    const char* gestures[] = {"controls.tap", "controls.hold", "controls.double", "action.28",
                              "action.29",    "action.30",     "action.31"};
    m_buttons.emplace_back(text(gestures[w.gesture]), [this, commit] {
        auto& v = m_settings.widgets[m_widget].gesture;
        v = (v + 1) % 7;
        commit();
    });
}
