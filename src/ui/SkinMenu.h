#pragma once
#include "core/SkinLibrary.h"
#include "core/SkinPicker.h"
#include "ui/Menu.h"

class SkinMenu final : public Menu {
public:
    SkinMenu(Skins::Library&,Localization&,platform::Clipboard*,std::function<void()> back,
             std::function<void()> apply,std::function<std::future<Platform::SkinFile>()> pick);
    void render(UIRenderer&,int,int) override;
    void tick(float dt) override;
    void onKeyPress(int,int) override;
    void onChar(unsigned int) override;
    void onMouseMove(double,double) override;
    void onMouseButton(int,ButtonAction,double,double) override;
    void onScroll(double) override;
    void onPointerCancel() override;
    bool capturesPointerDrag(double,double) const override;
    bool wantsTextInput() const override;
private:
    enum class Mode { Browse, Rename, Delete, Path };
    Skins::Library& library;
    Localization& loc;
    std::function<void()> back,changed;
    std::function<std::future<Platform::SkinFile>()> pick;
    std::future<Platform::SkinFile> pending;
    Mode mode=Mode::Browse;
    TextEditBuffer input;
    std::string message;
    std::vector<Button> buttons;
    int focus=0,pressed=-1;
    size_t index=0,page=0;
    Skins::Appearance draft;
    Skins::Pixels pixels{};
    glm::vec4 viewport{};
    float angle=.35f;
    double lastX=0;
    bool dragging=false;
    void select(size_t);
    void rebuild();
    void submit();
    void importFile(const std::vector<uint8_t>& bytes);
    std::string name(size_t) const;
    void navigate(int delta);
};
