#pragma once

#include "ui/Menu.h"
#include "renderer/VoxelGi.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

enum class SettingsPage {
    General,
    Audio,
    Video,
    Quality,
    EnhancedVisuals,
    Lod,
    KeyBindings,
    KeyboardMouse,
    Controller,
    Touch
};

inline SettingsPage settingsParentPage(SettingsPage page) {
    switch (page) {
        case SettingsPage::KeyboardMouse:
        case SettingsPage::Controller:
        case SettingsPage::Touch:
            return SettingsPage::KeyBindings;
        case SettingsPage::Video:
        case SettingsPage::Audio:
            return SettingsPage::General;
        case SettingsPage::Lod:
        case SettingsPage::Quality:
        case SettingsPage::EnhancedVisuals:
            return SettingsPage::Video;
        case SettingsPage::KeyBindings:
        case SettingsPage::General:
            return SettingsPage::General;
    }
    return SettingsPage::General;
}

struct SettingsButtonLayout {
    float helpY = 0.0f;
    float firstButtonY = 0.0f;
    float buttonHeight = 0.0f;
    float buttonWidth = 0.0f;
    float leftX = 0.0f;
    float columnGap = 0.0f;
    size_t rowCount = 0;
    int columns = 2;
    size_t visibleRows = 0;
};

inline SettingsButtonLayout settingsButtonLayout(
    float screenWidth, float titleY, size_t buttonCount, bool hasHelp,
    bool standaloneLast = false) {
    constexpr float horizontalMargin = 14.0f;
    constexpr float columnGap = 8.0f;
    const float helpY = titleY - 34.0f;
    const float contentTop = hasHelp ? helpY - 10.0f : titleY - 18.0f;
    const size_t contentCount = buttonCount -
        (standaloneLast && buttonCount > 0 ? 1 : 0);
    const int columns=screenWidth<440.0f?1:2;
    const size_t contentRows=(contentCount+columns-1)/columns;
    const size_t rowCount = std::max<size_t>(1, contentRows);
    const float contentBottom = standaloneLast ? 72.0f : 14.0f;
    const size_t visibleRows=std::min(rowCount,static_cast<size_t>(
        std::max(1.0f,std::floor((contentTop-contentBottom)/35.0f))));
    const float buttonHeight = std::clamp(
        (contentTop - contentBottom) / visibleRows - 5.0f,
        30.0f, Config::UI_BUTTON_HEIGHT);
    const float buttonWidth = std::max(1.0f, std::min(
        Config::UI_BUTTON_WIDTH,
        (screenWidth-horizontalMargin*2-columnGap*(columns-1))/columns));
    return {helpY, contentTop - buttonHeight, buttonHeight, buttonWidth,
            (screenWidth-buttonWidth*columns-columnGap*(columns-1))*.5f,
            columnGap,rowCount,columns,visibleRows};
}

inline glm::vec2 settingsButtonPosition(
    const SettingsButtonLayout& layout, size_t index, size_t buttonCount,
    bool standaloneLast = false,int rowOffset = 0) {
    const bool isStandaloneLast = standaloneLast && buttonCount > 0 &&
        index + 1 == buttonCount;
    if (isStandaloneLast)
        return {layout.leftX + (layout.buttonWidth + layout.columnGap) *
            (layout.columns - 1) * .5f, 12.0f};
    const size_t row = index/layout.columns;
    const bool centeredLast = layout.columns==2 && buttonCount%2==1 && index+1==buttonCount;
    const float x = centeredLast && layout.columns==2
        ? layout.leftX + (layout.buttonWidth + layout.columnGap) * 0.5f
        : layout.leftX + static_cast<float>(index % layout.columns) *
            (layout.buttonWidth + layout.columnGap);
    return {x, layout.firstButtonY - (static_cast<float>(row)-rowOffset) *
        (layout.buttonHeight + 5.0f)};
}

inline int settingsGridNeighbor(int current, size_t buttonCount,
                                int columnDelta, int rowDelta,
                                bool standaloneLast = false,int columns = 2) {
    if (buttonCount == 0) return 0;
    const int count = static_cast<int>(buttonCount);
    if (columns==1) {
        if (columnDelta!=0 || rowDelta==0) return std::clamp(current,0,count-1);
        return (current+(rowDelta>0?1:-1)+count)%count;
    }
    const int contentCount = count - (standaloneLast ? 1 : 0);
    current = std::clamp(current, 0, count - 1);
    if (standaloneLast && current == count - 1) {
        if (columnDelta != 0 || rowDelta == 0) return current;
        return rowDelta > 0 ? 0 : std::max(0, contentCount - 1);
    }
    if (columnDelta != 0) {
        const int neighbor = current + (columnDelta > 0 ? 1 : -1);
        return neighbor >= 0 && neighbor < contentCount &&
            neighbor / 2 == current / 2
            ? neighbor : current;
    }
    if (rowDelta == 0) return current;
    const int column = current % 2;
    int neighbor = current + (rowDelta > 0 ? 2 : -2);
    if (neighbor >= 0 && neighbor < contentCount) return neighbor;
    if (standaloneLast && neighbor >= contentCount) return count - 1;
    if (standaloneLast && neighbor < 0) return count - 1;
    if (rowDelta > 0) return std::min(column, count - 1);
    const int lastInColumn = ((count - 1 - column) / 2) * 2 + column;
    return lastInColumn < count ? lastInColumn : std::max(0, lastInColumn - 2);
}

inline int frameRateFromSlider(float x, float left, float width) {
    if (width <= 0.0f) return ClientSettings::MIN_FRAME_RATE;
    const float position = std::clamp((x - left) / width, 0.0f, 1.0f);
    return ClientSettings::MIN_FRAME_RATE + static_cast<int>(std::lround(
        position * (ClientSettings::MAX_FRAME_RATE - ClientSettings::MIN_FRAME_RATE)));
}

inline float frameRateSliderFraction(int frameRate) {
    return static_cast<float>(std::clamp(
        frameRate, ClientSettings::MIN_FRAME_RATE, ClientSettings::MAX_FRAME_RATE) -
        ClientSettings::MIN_FRAME_RATE) /
        static_cast<float>(ClientSettings::MAX_FRAME_RATE - ClientSettings::MIN_FRAME_RATE);
}

inline uint8_t volumeFromSlider(float x, float left, float width) {
    if (width <= 0.0f) return 0;
    return static_cast<uint8_t>(std::lround(
        std::clamp((x - left) / width, 0.0f, 1.0f) * 100.0f));
}

inline float volumeSliderFraction(uint8_t volume) {
    return static_cast<float>(std::min<int>(volume, 100)) / 100.0f;
}

inline std::optional<int> parseLodDistance(const std::string& text) {
    if (text.empty() || !std::all_of(text.begin(), text.end(),
            [](unsigned char character) { return character >= '0' && character <= '9'; }))
        return std::nullopt;
    try {
        size_t consumed = 0;
        const int value = std::stoi(text, &consumed);
        if (consumed != text.size() || value < ClientSettings::MIN_LOD_DISTANCE ||
            value > ClientSettings::MAX_LOD_DISTANCE) return std::nullopt;
        return value;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

inline bool lodDistanceNeedsWarning(int value) {
    return value > ClientSettings::LOD_WARNING_DISTANCE;
}

class SettingsMenu : public Menu {
public:
    SettingsMenu(ClientSettings& settings, std::function<void()> onChanged,
                 std::function<void()> onBack, const Localization& localization,
                 std::function<VoxelGiStatus()> giStatus = {},
                 MenuBackdrop backdrop = MenuBackdrop::Blocks,
                 std::function<void()> onPerformance = {});

    void focusPerformance();

    void render(UIRenderer& ui, int screenWidth, int screenHeight) override;
    void onKeyPress(int key, int mods = 0) override;
    void onMouseMove(double x, double y) override;
    void onMouseButton(int button, ButtonAction action, double x, double y) override;
    void onScroll(double yOffset) override;
    void onPointerCancel() override;
    void onChar(unsigned int codepoint) override;
    bool wantsTextInput() const override { return m_lodDistanceEditing || m_naming || m_searching; }
    bool capturesPointerDrag(double x, double y) const override;
    bool capturingGamepad() const {
        return m_page == SettingsPage::Controller && m_captureAction >= 0;
    }
    bool capturingKeyboardMouse() const {
        return m_page == SettingsPage::KeyboardMouse && m_captureAction >= 0;
    }
    void onGamepadBinding(GamepadBinding binding);

private:
    MenuBackdrop m_backdrop;
    std::vector<Button> m_buttons;
    int m_selectedIdx = 0;
    int m_layoutSelection = -1;
    int m_rowOffset = 0;
    int m_layoutColumns = 2;
    int m_totalRows = 0;
    int m_visibleRows = 0;
    std::function<void()> m_onBack;
    std::function<void()> m_onChanged;
    std::function<void()> m_onPerformance;
    int m_performanceButton = -1;
    ClientSettings& m_settings;
    const Localization& m_localization;
    std::function<VoxelGiStatus()> m_giStatus;
    VoxelGiStatus m_displayedGiStatus{};
    SettingsPage m_page = SettingsPage::General;
    SettingsPage m_buttonPage = SettingsPage::General;
    int m_buttonControlOffset = 0;
    int m_controlOffset = 0;
    int m_captureAction = -1;
    int m_detail=-1, m_slot=0, m_conflict=-1, m_modifier=0;
    bool m_chord=false;
    InputBinding m_keyCandidate;
    GamepadBinding m_padCandidate;
    template<class B> void changeBinding(BindingTable<B>& table,B candidate,int choice);
    void bindingList();
    void editBindings();
    void profileButtons();
    int m_device=-1, m_group=-1;
    bool m_naming=false;
    int m_contextFilter=-1;
    bool m_searching=false;
    TextEditBuffer m_search{"",32};
    TextEditBuffer m_name{"",24};
    int m_widget=-1;
    bool m_arrange=false,m_moving=false;
    int m_width=1,m_height=1;
    void touchButtons();
    int m_pressedButton = -1;
    int m_frameRateButton = -1;
    std::array<int, 4> m_volumeButtons{{-1, -1, -1, -1}};
    int m_backButton = -1;
    bool m_frameRateDragging = false;
    int m_volumeDragging = -1;
    TextEditBuffer m_lodDistanceText{{}, 4};
    bool m_lodDistanceEditing = false;
    bool m_lodDistanceInvalid = false;
    bool m_lodWarningPending = false;
    int m_pendingLodDistance = 0;

    void cycleRenderDistance();
    void toggleCloudRendering();
    void cycleCloudRenderDistance();
    void toggleAutoJump();
    std::string labelForRenderDist() const;
    std::string labelForCloudRenderDist() const;
    std::string labelForAutoJump() const;
    void showPage(SettingsPage page);
    void refreshButtons();
    void renderQualityTable(UIRenderer& ui, int width, int height, float titleY);
    void assignBinding(InputBinding binding);
    void assignGamepadBinding(GamepadBinding binding);
    std::string frameRateLabel() const;
    void setFrameRateFromPointer(double x);
    uint8_t& volumeSetting(size_t index);
    std::string volumeLabel(size_t index) const;
    void adjustVolume(size_t index, int delta);
    void setVolumeFromPointer(size_t index, double x);
    void beginLodDistanceEdit();
    void commitLodDistanceEdit();
};
