#include "world/BlockEntityLogic.h"
#include "game/NetherProgression.h"
#include "ui/ContainerScreen.h"

#include "game/SurvivalRules.h"
#include "ui/UIRenderer.h"
#include "ui/UIStyle.h"
#include "ui/UILayout.h"
#include "game/InventoryInteraction.h"
#include "game/SessionAccess.h"
#include "world/BlockEntity.h"

#include "core/Window.h"
#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/RuntimeClock.h"
#endif
#include <algorithm>

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.runtime_clock;
#endif

bool ContainerScreen::open(IContainerAccess& access, const glm::ivec3& position) {
    m_gamepadFocus=false;m_focusIndex=0;m_slotFeedback={};
    m_naming = false; m_name.setText("");
    m_access = &access;
    m_position = position;
    if (commandsEnabled()) m_commands->openInventoryWindow(InventoryWindowKind::Container, position);
    return commandsEnabled() || valid();
}

bool ContainerScreen::valid() const {
    if (commandsEnabled()) {
        const auto view = m_commands->inventoryWindow();
        return m_access && (m_commands->inventoryWindowPending() ||
            (view.kind == InventoryWindowKind::Container && view.position == m_position && view.container));
    }
    return m_access && m_access->blockEntityAt(m_position) != nullptr;
}

bool ContainerScreen::contains(const Rect& r, int x, int y) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

void ContainerScreen::layout(int width, int height) {
    constexpr float slot = 44, gap = 4;
    const UiCanvasFit fit(width,height,460,480);
    m_layoutScale=fit.scale;m_panelRect=fit.transform(Rect{0,0,460,480});
    const float x0=16,invY=32;
    for (size_t i = 0; i < m_inventoryRects.size(); ++i) {
        const int row = i < 9 ? 0 : 1 + static_cast<int>((i - 9) / 9);
        const int col = i < 9 ? static_cast<int>(i) : static_cast<int>((i - 9) % 9);
        const int visual = row == 0 ? 0 : 4 - row;
        m_inventoryRects[i] = {x0 + col * (slot + gap), invY + visual * (slot + gap), slot, slot};
    }
    for (auto& rect : m_containerRects) rect = {};
    const BlockEntity* entity = m_access ? m_access->blockEntityAt(m_position) : nullptr;
    if (!entity) return;
    if (entity->type == BlockEntityType::Chest) {
        const float y0 = invY + 235.0f;
        for (int i = 0; i < 27; ++i)
            m_containerRects[i] = {x0 + (i % 9) * (slot + gap),
                y0 + (2 - i / 9) * (slot + gap), slot, slot};
    } else if (isWorkstation(entity->type)) {
        m_containerRects[0] = {40, invY + 285, slot, slot};
        m_containerRects[1] = {120, invY + 285, slot, slot};
        m_containerRects[2] = {360, invY + 285, slot, slot};
        for (unsigned i = 0; i < 3; ++i) m_offerRects[i] = fit.transform(Rect{190, invY + 350 - i * 42.f, 246, 36});
        m_nameRect = fit.transform(Rect{32, invY + 350, 396, 32});
    } else if(entity->type==BlockEntityType::BrewingStand) {
        for(int i=0;i<3;++i)m_containerRects[i]={100.f+i*80.f,invY+235,slot,slot};
        m_containerRects[3]={180,invY+335,slot,slot};m_containerRects[4]={300,invY+335,slot,slot};
    } else if(entity->type==BlockEntityType::SmithingTable) {
        for(int i=0;i<3;++i)m_containerRects[i]={36.f+i*80.f,invY+285,slot,slot};
        m_containerRects[3]={368,invY+285,slot,slot};
    } else {
        const float cx=230,cy=invY+285;
        m_containerRects[0] = {cx - 120, cy + 36, slot, slot};
        m_containerRects[1] = {cx - 120, cy - 24, slot, slot};
        m_containerRects[2] = {cx + 76, cy + 6, slot, slot};
    }
    for (auto& r:m_inventoryRects) r=fit.transform(r);
    for (auto& r:m_containerRects) r=fit.transform(r);

}

void ContainerScreen::drawStack(UIRenderer& ui, const Rect& r,
                                const ItemStack& stack, bool hovered, bool selected, UiFeedback* feedback) {
    UiTheme::slot(ui, r.x, r.y, r.w, r.h,
                  selected?UiTheme::WidgetState::Selected:
                  hovered ? UiTheme::WidgetState::Hover
                          : UiTheme::WidgetState::Normal,
                  UiTheme::SLOT,1,feedback);
    if (stack.empty()) return;
    const float s=r.w/44;
    ui.drawItemIcon(r.x+4*s,r.y+4*s,r.w-8*s,r.h-8*s,stack);
    ui.drawDurability(r.x+3*s,r.y+2*s,r.w-6*s,stack);
    if (stack.count > 1)
        UiTheme::textWithShadow(ui, std::to_string(stack.count),
                                r.x+r.w-16*s,r.y+2*s,.9f*s, glm::vec3(1));
}

void ContainerScreen::moveStack(ItemStack& cursor, ItemStack& slot, bool right) {
    InventoryInteraction::click(cursor,slot,right);
}

void ContainerScreen::quickMove(int x,int y) {
    if (command(InventoryOperation::QuickMove, hoveredStack(x, y))) return;
    BlockEntity* entity=m_access?m_access->blockEntityAt(m_position):nullptr;if(!entity)return;
    for(size_t i=0;i<m_inventoryRects.size();++i)if(contains(m_inventoryRects[i],x,y)){
        auto& source=m_inventory.slot(i);std::vector<ItemStack*> targets;
        if(entity->type==BlockEntityType::Chest)for(auto& slot:entity->chest)targets.push_back(&slot);
        else if(findSmeltingRecipe(source.id))targets.push_back(&entity->input);
        else if(fuelTicks(source.id))targets.push_back(&entity->fuel);
        InventoryInteraction::transfer(source,targets);return;
    }
    const int count=containerStackCount(entity->type);
    for(int i=0;i<count;++i)if(contains(m_containerRects[i],x,y)){
        ItemStack* source=containerStack(*entity,i);
        std::vector<ItemStack*> targets;for(size_t slot=0;slot<36;++slot)targets.push_back(&m_inventory.slot(slot));
        InventoryInteraction::transfer(*source,targets);return;
    }
}

void ContainerScreen::render(UIRenderer& ui, int width, int height, int mx, int my) {
    syncCommands();
    layout(width, height);
    m_pointerX=mx;m_pointerY=my;
    if(m_gamepadFocus){updateFocusPosition();mx=m_focusX;my=m_focusY;}
    const BlockEntity* entity = m_access ? m_access->blockEntityAt(m_position) : nullptr;
    if (!entity) return;
    ui.drawRect(0, 0, static_cast<float>(width), static_cast<float>(height), {0,0,0,.62f});
    const auto drawSlot=[&](size_t index,const Rect& rect,const ItemStack& stack,bool hovered,bool selected=false) {
        auto& feedback=m_slotFeedback[index];
        drawStack(ui,rect,stack,hovered,selected||(m_gamepadFocus&&hovered),&feedback);
    };
    const float scale=m_layoutScale;
    UiTheme::panel(ui,m_panelRect.x,m_panelRect.y,m_panelRect.w,m_panelRect.h);
    UiTheme::rect(ui,m_panelRect.x+16*scale,m_panelRect.y+242*scale,
                  m_panelRect.w-32*scale,1,UiTheme::BORDER);
    const std::string title=ui.localization().text(
        entity->type==BlockEntityType::EnchantingTable?"container.enchanting":entity->type==BlockEntityType::Anvil?"container.anvil":entity->type==BlockEntityType::Grindstone?"container.grindstone":entity->type==BlockEntityType::Chest?"container.chest":entity->type==BlockEntityType::BrewingStand?"container.brewing":entity->type==BlockEntityType::SmithingTable?"container.smithing":"container.furnace");
    UiTheme::textWithShadow(ui,title,m_panelRect.x+16*scale,m_panelRect.y+432*scale,
        UiTheme::fittedScale(ui,title,2*scale,m_panelRect.w-32*scale),UiTheme::TEXT);
    for (size_t i=0;i<m_inventoryRects.size();++i)
        drawSlot(i,m_inventoryRects[i],m_inventory.slot(i),contains(m_inventoryRects[i],mx,my));
    for(int i=0;i<containerStackCount(entity->type);++i)
        drawSlot(36+i,m_containerRects[i],*containerStack(*entity,i),contains(m_containerRects[i],mx,my));
    if (entity->type == BlockEntityType::EnchantingTable) {
        for (unsigned i = 0; i < 3; ++i) {
            const auto& r = m_offerRects[i];
            UiTheme::slot(ui, r.x, r.y, r.w, r.h, contains(r,mx,my) ? UiTheme::WidgetState::Hover : UiTheme::WidgetState::Normal);
            std::string label = "-";
            if (entity->offerRequired[i] && entity->offerClue[i] < ENCHANTMENTS.size()) {
                const auto key = std::string(ENCHANTMENTS[entity->offerClue[i]].key);
                label = ui.localization().text("enchantment." + key.substr(key.find(':') + 1)) + " " + std::to_string(entity->offerClueLevel[i]) + "   " + std::to_string(entity->offerRequired[i]);
            }
            if (entity->offerFailure[i]) label += " (" + ui.localization().text("enchanting.failure."+std::to_string(entity->offerFailure[i])) + ")";
            UiTheme::textWithShadow(ui,label,r.x+6*scale,r.y+20*scale,UiTheme::fittedScale(ui,label,scale,r.w-12*scale),entity->offerFailure[i] ? glm::vec3(1,.5f,.5f) : UiTheme::TEXT);
            if (entity->offerRequired[i]) {
                const auto fee = ui.localization().text("enchanting.cost") + " " + std::to_string(i+1) + "  " + ui.localization().text("item.434") + " " + std::to_string(i+1);
                UiTheme::textWithShadow(ui,fee,r.x+6*scale,r.y+5*scale,UiTheme::fittedScale(ui,fee,.7f*scale,r.w-12*scale),UiTheme::TEXT_DIM);
            }
        }
    } else if (entity->type == BlockEntityType::Anvil) {
        UiTheme::slot(ui,m_nameRect.x,m_nameRect.y,m_nameRect.w,m_nameRect.h,m_naming ? UiTheme::WidgetState::Selected : UiTheme::WidgetState::Normal);
        const auto name = m_naming ? m_name.text() + "_" : entity->rename.value_or(entity->chest[0].components.customName());
        UiTheme::textWithShadow(ui,name,m_nameRect.x+8*scale,m_nameRect.y+10*scale,scale,UiTheme::TEXT);
        const auto label = ui.localization().text(entity->workFailure ? "enchanting.failure."+std::to_string(entity->workFailure) : entity->workTooExpensive ? "enchanting.too_expensive" : "enchanting.cost") + (entity->workTooExpensive ? "" : " " + std::to_string(entity->workCost));
        UiTheme::textWithShadow(ui,label,m_panelRect.x+190*scale,m_panelRect.y+280*scale,scale,entity->workTooExpensive ? glm::vec3(1,.3f,.3f) : glm::vec3(.4f,1,.4f));
    } else if(entity->type==BlockEntityType::BrewingStand) {
        UiTheme::progressBar(ui,m_containerRects[3].x,m_containerRects[3].y-30*scale,44*scale,10*scale,
            entity->cookProgress/static_cast<float>(BREWING_TICKS),UiTheme::ACCENT);
        UiTheme::textWithShadow(ui,std::to_string(entity->burnRemaining),m_containerRects[4].x,m_containerRects[4].y-20*scale,scale,UiTheme::TEXT);
    } else if(entity->type==BlockEntityType::SmithingTable) {
        UiTheme::sprite(ui,m_containerRects[2].x+66*scale,m_containerRects[2].y+16*scale,2*scale,UiTheme::ARROW_RIGHT,UiTheme::ARROW_PALETTE);
    } else if(entity->type==BlockEntityType::Furnace) {
        if (entity->burnTotal) {
            const float burn = std::clamp(
                static_cast<float>(entity->burnRemaining) /
                static_cast<float>(entity->burnTotal), 0.0f, 1.0f);
            UiTheme::sprite(ui, m_containerRects[1].x + 48.0f*scale,
                            m_containerRects[1].y + 6.0f*scale, 1.5f*scale,
                            UiTheme::FLAME, UiTheme::FLAME_PALETTE,
                            0.55f + 0.45f * burn);
        }
        if (entity->cookTotal) {
            const float cook = std::clamp(
                static_cast<float>(entity->cookProgress) /
                static_cast<float>(entity->cookTotal), 0.0f, 1.0f);
            UiTheme::progressBar(ui, m_containerRects[0].x + 55.0f*scale,
                                 m_containerRects[0].y + 16.0f*scale, 100.0f*scale, 12.0f*scale,
                                 cook, UiTheme::ACCENT);
            UiTheme::sprite(ui, m_containerRects[0].x + 157.0f*scale,
                            m_containerRects[0].y + 17.0f*scale, 2.0f*scale,
                            UiTheme::ARROW_RIGHT, UiTheme::ARROW_PALETTE);
        }
    }
    if (!m_cursor.empty()) drawStack(ui,{static_cast<float>(mx+8),static_cast<float>(my+8),38,38},m_cursor,true);
    if (m_cursor.empty()) {
        for (size_t i=0;i<m_inventoryRects.size();++i)
            if (contains(m_inventoryRects[i],mx,my) && !m_inventory.slot(i).empty())
                ui.drawTooltip(mx+12,my+12,m_inventory.slot(i));
        const int count = containerStackCount(entity->type);
        for (int i=0;i<count;++i) if (contains(m_containerRects[i],mx,my)) {
            const ItemStack* stack=containerStack(*entity,i);
            if (!stack->empty()) ui.drawTooltip(mx+12,my+12,*stack);
        }
    }
}

void ContainerScreen::click(int button, int x, int y) {
    const auto* station = m_access ? m_access->blockEntityAt(m_position) : nullptr;
    if (station && commandsEnabled()) {
        if (station->type == BlockEntityType::EnchantingTable) for (unsigned i = 0; i < 3; ++i) if (contains(m_offerRects[i],x,y)) {
            InventoryAction action; action.operation = InventoryOperation::Enchant; action.argument = static_cast<uint16_t>(i); m_commands->submitInventoryAction(std::move(action)); return;
        }
        if (station->type == BlockEntityType::Anvil && contains(m_nameRect,x,y)) {
            m_name.setText(station->rename.value_or(station->chest[0].components.customName())); m_naming = true; return;
        }
    }
    m_naming = false;
    if (command(InventoryOperation::Click, hoveredStack(x, y), 0, button == MouseButton::Right)) return;
    BlockEntity* entity = m_access ? m_access->blockEntityAt(m_position) : nullptr;
    if (!entity) return;
    const bool right = button == MouseButton::Right;
    for (size_t i=0;i<m_inventoryRects.size();++i) if (contains(m_inventoryRects[i],x,y)) {
        moveStack(m_cursor,m_inventory.slot(i),right); return;
    }
    const int count = containerStackCount(entity->type);
    for (int i=0;i<count;++i) if (contains(m_containerRects[i],x,y)) {
        if (entity->type == BlockEntityType::Chest) moveStack(m_cursor,entity->chest[i],right);
        else if (i == 0 && (m_cursor.empty() || findSmeltingRecipe(m_cursor.id)))
            moveStack(m_cursor,entity->input,right);
        else if (i == 1 && (m_cursor.empty() || fuelTicks(m_cursor.id)))
            moveStack(m_cursor,entity->fuel,right);
        else if (i == 2 && m_cursor.empty()) moveStack(m_cursor,entity->output,right);
        return;
    }
}

void ContainerScreen::onMouseButton(int button,ButtonAction action,int x,int y,int mods) {
    syncCommands();
    m_pointerX=x;m_pointerY=y;
    if(action==ButtonAction::Press){m_gamepadFocus=false;m_focusX=x;m_focusY=y;}
    if (button!=MouseButton::Left && button!=MouseButton::Right) return;
    if (action==ButtonAction::Press) { m_pressed=true;m_button=button;m_pressX=x;m_pressY=y;m_pressMods=mods;
        m_cursorHeldAtPress=!m_cursor.empty();m_dragTargets.clear();return; }
    if (action!=ButtonAction::Release || !m_pressed || m_button!=button) return;
    if((m_pressMods&KeyModifier::Shift)&&button==MouseButton::Left){quickMove(x,y);m_pressed=false;m_button=-1;return;}
    const int dx=x-m_pressX,dy=y-m_pressY;const bool dragged=dx*dx+dy*dy>=16;
    const double now=RuntimeClock::seconds(RuntimeClock{}.now());
    if(dragged&&m_cursorHeldAtPress&&!m_dragTargets.empty()) {
        if (commandsEnabled()) gesture(InventoryOperation::Distribute, m_dragTargets, button == MouseButton::Right);
        else InventoryInteraction::distribute(m_cursor,m_dragTargets,button==MouseButton::Right);
    }
    else if(!dragged&&button==MouseButton::Left&&!m_cursor.empty()&&m_lastClickSeconds>=0&&now-m_lastClickSeconds<=.30){
        std::vector<ItemStack*> sources;for(size_t i=0;i<36;++i)sources.push_back(&m_inventory.slot(i));
        BlockEntity* entity=m_access?m_access->blockEntityAt(m_position):nullptr;if(entity){if(entity->type==BlockEntityType::Chest)for(auto& slot:entity->chest)sources.push_back(&slot);
            else{sources.push_back(&entity->input);sources.push_back(&entity->fuel);sources.push_back(&entity->output);}}
        if (commandsEnabled()) gesture(InventoryOperation::Gather, sources);
        else InventoryInteraction::gather(m_cursor,sources);
    } else if (dragged) { click(button,m_pressX,m_pressY);click(button,x,y); } else click(button,x,y);
    m_lastClickSeconds=now;
    m_pressed=false;m_button=-1;
}

void ContainerScreen::onMouseMove(int x,int y){
    m_gamepadFocus=false;m_pointerX=x;m_pointerY=y;if(!m_pressed||!m_cursorHeldAtPress)return;ItemStack* target=nullptr;
    for(size_t i=0;i<m_inventoryRects.size();++i)if(contains(m_inventoryRects[i],x,y)){target=&m_inventory.slot(i);break;}
    BlockEntity* entity=m_access?m_access->blockEntityAt(m_position):nullptr;if(!target&&entity&&entity->type==BlockEntityType::Chest)
        for(int i=0;i<27;++i)if(contains(m_containerRects[i],x,y)){target=&entity->chest[i];break;}
    if(target&&std::find(m_dragTargets.begin(),m_dragTargets.end(),target)==m_dragTargets.end())m_dragTargets.push_back(target);}

std::vector<ContainerScreen::Rect> ContainerScreen::focusRects() const {
    std::vector<Rect> rects(m_inventoryRects.begin(),m_inventoryRects.end());
    const BlockEntity* entity=m_access?m_access->blockEntityAt(m_position):nullptr;
    const int count=entity?(containerStackCount(entity->type)):0;
    for(int i=0;i<count;++i)rects.push_back(m_containerRects[static_cast<size_t>(i)]);
    if (entity && entity->type == BlockEntityType::EnchantingTable) for (const auto& rect : m_offerRects) rects.push_back(rect);
    if (entity && entity->type == BlockEntityType::Anvil) rects.push_back(m_nameRect);
    return rects;
}

void ContainerScreen::updateFocusPosition() {
    const auto rects=focusRects();
    if (rects.empty()) return;
    m_focusIndex=std::clamp(m_focusIndex,0,static_cast<int>(rects.size())-1);
    const auto& r=rects[static_cast<size_t>(m_focusIndex)];
    m_focusX=static_cast<int>(r.x+r.w*.5f);m_focusY=static_cast<int>(r.y+r.h*.5f);
}

void ContainerScreen::onGamepadNavigate(int dx,int dy) {
    const auto rects=focusRects();
    if (rects.empty()) return;
    if (!m_gamepadFocus) {
        m_focusIndex=0;
        for (size_t i=0;i<rects.size();++i)
            if (contains(rects[i],m_pointerX,m_pointerY)) { m_focusIndex=static_cast<int>(i);break; }
    }
    m_gamepadFocus=true;
    m_focusIndex=uiDirectionalNeighbor(rects,m_focusIndex,dx,dy);
    updateFocusPosition();
}


void ContainerScreen::onGamepadAction(int action) {
    onGamepadNavigate(0,0);
    if(action==2)quickMove(m_focusX,m_focusY);
    else click(action==1?MouseButton::Right:MouseButton::Left,m_focusX,m_focusY);
}

ItemStack* ContainerScreen::hoveredStack(int x, int y) {
    for (size_t i = 0; i < m_inventoryRects.size(); ++i)
        if (contains(m_inventoryRects[i], x, y)) return &m_inventory.slot(i);
    BlockEntity* entity = m_access ? m_access->blockEntityAt(m_position) : nullptr;
    if (!entity) return nullptr;
    const int count = containerStackCount(entity->type);
    for (int i = 0; i < count; ++i) {
        if (!contains(m_containerRects[static_cast<size_t>(i)], x, y)) continue;
        return containerStack(*entity,i);
    }
    return nullptr;
}

bool ContainerScreen::swapHoveredWithHotbar(int hotbarSlot) {
    if (hotbarSlot < 0 || hotbarSlot >= static_cast<int>(InventoryModel::HOTBAR_SIZE))
        return false;
    ItemStack* hovered = hoveredStack(m_pointerX, m_pointerY);
    if (!hovered) return false;
    if (command(InventoryOperation::SwapHotbar, hovered, static_cast<uint16_t>(hotbarSlot))) return true;
    ItemStack& hotbar = m_inventory.slot(static_cast<size_t>(hotbarSlot));
    if (hovered == &hotbar) return true;
    BlockEntity* entity=m_access?m_access->blockEntityAt(m_position):nullptr;
    if(entity&&entity->type==BlockEntityType::Furnace){
        if(hovered==&entity->input&&!hotbar.empty()&&!findSmeltingRecipe(hotbar.id))return false;
        if(hovered==&entity->fuel&&!hotbar.empty()&&!fuelTicks(hotbar.id))return false;
        if(hovered==&entity->output&&!hotbar.empty())return false;
    }
    std::swap(*hovered, hotbar);
    return true;
}

bool ContainerScreen::swapHoveredWithOffhand() {
    ItemStack* hovered = hoveredStack(m_pointerX, m_pointerY);
    if (!hovered) return false;
    if (command(InventoryOperation::SwapOffhand, hovered)) return true;
    ItemStack& offhand = m_inventory.offhand();
    if (hovered == &offhand) return true;
    BlockEntity* entity=m_access?m_access->blockEntityAt(m_position):nullptr;
    if(entity&&entity->type==BlockEntityType::Furnace){
        if(hovered==&entity->input&&!offhand.empty()&&!findSmeltingRecipe(offhand.id))return false;
        if(hovered==&entity->fuel&&!offhand.empty()&&!fuelTicks(offhand.id))return false;
        if(hovered==&entity->output&&!offhand.empty())return false;
    }
    std::swap(*hovered, offhand);
    return true;
}

ItemStack ContainerScreen::dropHovered(bool entireStack) {
    ItemStack* hovered = hoveredStack(m_pointerX, m_pointerY);
    if (!hovered || hovered->empty()) return {};
    if (command(InventoryOperation::Drop, hovered, 0, entireStack)) return {};
    if (!entireStack) return InventoryInteraction::takeOne(*hovered);
    ItemStack dropped = *hovered;
    hovered->clear();
    return dropped;
}

void ContainerScreen::close(const std::function<void(ItemStack)>& drop) {
    m_naming = false;
    if (commandsEnabled()) { m_commands->closeInventoryWindow(); m_cursor.clear(); m_access = nullptr; onPointerCancel(); return; }
    if (!m_cursor.empty()) {
        const uint32_t remaining=m_inventory.add(m_cursor);
        if (remaining) { m_cursor.count=static_cast<uint8_t>(remaining);drop(m_cursor); }
        m_cursor.clear();
    }
    m_access=nullptr;m_pressed=false;m_button=-1;
}

void ContainerScreen::onPointerCancel() {
    m_pressed=false;m_button=-1;
    m_dragTargets.clear();m_cursorHeldAtPress=false;
}

void ContainerScreen::syncCommands() {
    if (commandsEnabled()) m_cursor = m_commands->inventoryWindow().cursor;
}
std::optional<InventorySlot> ContainerScreen::logicalSlot(const ItemStack* stack) const {
    for (size_t i = 0; i < 36; ++i) if (stack == &m_inventory.slot(i)) return InventorySlot{InventoryArea::Storage, static_cast<uint8_t>(i)};
    const auto* container = m_access ? m_access->blockEntityAt(m_position) : nullptr;
    if (!container) return std::nullopt;
    for(int i=0;i<containerStackCount(container->type);++i)
        if(stack==containerStack(*container,i))return InventorySlot{InventoryArea::Container,static_cast<uint8_t>(i)};
    return std::nullopt;
}
bool ContainerScreen::command(InventoryOperation operation, ItemStack* stack, uint16_t argument, bool alternate) {
    if (!commandsEnabled()) return false;
    if (const auto slot = logicalSlot(stack)) { InventoryAction action; action.operation = operation; action.slot = *slot; action.argument = argument; action.alternate = alternate; m_commands->submitInventoryAction(std::move(action)); }
    syncCommands(); return true;
}
void ContainerScreen::gesture(InventoryOperation operation, const std::vector<ItemStack*>& targets, bool alternate) {
    InventoryAction action; action.operation = operation; action.alternate = alternate;
    for (auto* target : targets) if (const auto slot = logicalSlot(target)) action.targets.push_back(*slot);
    m_commands->submitInventoryAction(std::move(action)); syncCommands();
}

void ContainerScreen::onText(std::string_view text) {
    if (!m_naming || !commandsEnabled()) return;
    auto candidate = m_name;
    if (!candidate.insert(text) || !ItemComponents::validName(candidate.text())) return;
    m_name = std::move(candidate);
    InventoryAction action; action.operation = InventoryOperation::Rename; action.text = m_name.text();
    m_commands->submitInventoryAction(std::move(action));
}
bool ContainerScreen::onKey(int key, int mods) {
    if (!m_naming) return false;
    const bool selecting = (mods & KeyModifier::Shift) != 0;
    bool changed = false;
    if (key == Key::Enter || key == Key::Escape) { m_naming = false; return true; }
    if (key == Key::Backspace) changed = m_name.backspace();
    else if (key == Key::Delete) changed = m_name.eraseForward();
    else if (key == Key::Left) m_name.moveLeft(selecting);
    else if (key == Key::Right) m_name.moveRight(selecting);
    else if (key == Key::Home) m_name.moveHome(selecting);
    else if (key == Key::End) m_name.moveEnd(selecting);
    else if ((mods & KeyModifier::Control) && key == Key::A) m_name.selectAll();
    else if ((mods & KeyModifier::Control) && key == Key::C) m_name.copySelection();
    else if ((mods & KeyModifier::Control) && key == Key::X) changed = m_name.cutSelection();
    else if ((mods & KeyModifier::Control) && key == Key::V) { auto candidate = m_name; if (candidate.pasteClipboard() && ItemComponents::validName(candidate.text())) { m_name = std::move(candidate); changed = true; } }
    if (changed && commandsEnabled()) { InventoryAction action; action.operation = InventoryOperation::Rename; action.text = m_name.text(); m_commands->submitInventoryAction(std::move(action)); }
    return true;
}
