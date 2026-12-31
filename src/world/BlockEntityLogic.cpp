#include "world/BlockEntityLogic.h"
#include "game/SurvivalRules.h"
#include "game/NetherProgression.h"
#include <algorithm>

bool tickFurnace(BlockEntity& entity, const Plugins::ContentState& registry){
    if(entity.type==BlockEntityType::BrewingStand)return tickBrewingStand(entity);
    if(entity.type==BlockEntityType::SmithingTable) {
        const auto result=smithingResult(entity.chest[0],entity.chest[1],entity.chest[2]);
        const bool changed=result != entity.output;
        entity.output=result;return changed;
    }
    if(entity.type!=BlockEntityType::Furnace) return false;
    bool changed=false;
    const SmeltingRecipe* recipe=entity.input.empty()?nullptr:findSmeltingRecipe(entity.input.id, registry);
    const bool fits=recipe&&(entity.output.empty()||(entity.output.id==recipe->output.id&&
        entity.output.count+recipe->output.count<=getItemProps(entity.output.id, registry).maxStack));
    if(entity.burnRemaining==0&&fits&&!entity.fuel.empty()){const uint16_t burn=fuelTicks(entity.fuel.id, registry);
        if(burn){entity.burnRemaining=entity.burnTotal=burn;if(!--entity.fuel.count)entity.fuel.clear();changed=true;}}
    if(entity.burnRemaining>0){--entity.burnRemaining;changed=true;}
    if(entity.burnRemaining>0&&fits){entity.cookTotal=recipe->cookTicks;if(++entity.cookProgress>=entity.cookTotal){entity.cookProgress=0;
        if(recipe->experienceMilli) {
            auto& experience = entity.furnaceExperience;
            const auto key = smeltingRecipeKey(*recipe, registry);
            auto record = experience.find(key);
            if (record == experience.end()) {
                if (experience.size() < BlockEntity::MAX_FURNACE_EXPERIENCE_RECIPES)
                    record = experience.emplace(key, 0).first;
                else
                    record = std::min_element(experience.begin(), experience.end(),
                        [](const auto& a, const auto& b) { return a.second < b.second; });
            }
            auto& pending = record->second;
            pending=std::min<uint64_t>(uint64_t(INT32_MAX)*1000,pending+recipe->experienceMilli);
        }
        if(!--entity.input.count)entity.input.clear();
        if(entity.output.empty())entity.output=recipe->output;else entity.output.count+=recipe->output.count;}changed=true;}
    else if(entity.cookProgress){entity.cookProgress=0;changed=true;}
    return changed;
}
