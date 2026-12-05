#include "plugins/PluginManager.h"
#include "plugins/ContentMutation.h"
#include "plugins/ContentQueries.h"
#include "game/EnchantingRules.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <span>

namespace Plugins {
namespace {
constexpr uint32_t BREWING = MC_RECIPE_FURNACE + 1;
constexpr uint32_t SMITHING = BREWING + 1;
constexpr std::array BREWING_ROLES{"bottle", "reagent"};
constexpr std::array SMITHING_ROLES{"template", "base", "addition"};

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

uint32_t number(const Json& json, const char* field, uint32_t fallback) {
    const double value = json.numeric(field, fallback);
    require(value >= 0 && value <= UINT16_MAX && std::floor(value) == value,
            json.source + ": Expected bounded integer for " + field);
    return static_cast<uint32_t>(value);
}

ItemId recipeItem(const std::string& key, const std::string& field) {
    try {
        const auto item = resolveItem(key);
        if (item == ItemId::EMPTY || !availableItem(item))
            throw std::runtime_error("Expected an available nonempty item");
        return item;
    } catch (const std::exception& error) {
        throw std::runtime_error(field + " (" + key + "): " + error.what());
    }
}
std::vector<ItemId> ingredientItems(const ContentState& state, const std::string& entry,
                                    const std::string& field) {
    if (entry.front() != '#') return {recipeItem(entry, field)};
    const auto group = state.itemGroups.find(entry.substr(1));
    require(group != state.itemGroups.end(), field + ": Unknown item group " + entry);
    return group->second;
}

std::vector<std::string> stableKeys(const std::vector<ItemId>& items) {
    std::vector<std::string> keys;
    for (const auto item : items) keys.push_back(itemKey(item));
    std::sort(keys.begin(), keys.end());
    return keys;
}

bool upgradeEquipment(const ItemProperties& properties) {
    return properties.maxStack == 1 && properties.maxDurability > 0 &&
        (properties.kind == ItemKind::Tool || properties.kind == ItemKind::Weapon ||
         properties.kind == ItemKind::Armor);
}

void validateWorkstation(const WorkstationRecipe& recipe) {
    const auto& output = getItemProps(recipe.output.id);
    if (recipe.brewing) {
        require(recipe.output.count == 1 && output.maxStack == 1,
                "result: Brewing requires one item with stack limit one");
        for (auto item : recipe.ingredients[0])
            require(getItemProps(item).maxStack == 1,
                    "ingredients/bottle (" + itemKey(item) + "): Expected stack limit one");
    } else if (recipe.preserveBase) {
        require(recipe.output.count == 1 && upgradeEquipment(output),
                "result: preserve_base requires one unstackable piece of durable equipment");
        for (auto item : recipe.ingredients[1]) {
            const auto& base = getItemProps(item);
            require(upgradeEquipment(base) && base.kind == output.kind && base.tool == output.tool &&
                    (base.kind != ItemKind::Armor ||
                     EnchantingRules::armorSlot(item) == EnchantingRules::armorSlot(recipe.output.id)) &&
                    output.maxDurability >= base.maxDurability,
                    "ingredients/base (" + itemKey(item) +
                    "): preserve_base requires compatible equipment and sufficient result durability");
        }
    }
}

void requireFields(const Json& json, std::initializer_list<std::string_view> fields) {
    require(json.type == Json::Type::Object, json.source + ": Expected recipe object");
    for (const auto& [key, value] : json.object)
        require(std::find(fields.begin(), fields.end(), key) != fields.end(),
                value.source + ": Unexpected field " + key);
}
}

void PluginManager::itemGroup(MC_PluginContext& ctx, const MC_ItemGroupV1& definition) {
    require(definition.size >= sizeof(definition) && definition.key && definition.items &&
            definition.count > 0 && definition.count <= MC_MAX_ITEM_GROUP_MEMBERS,
            "Invalid item group descriptor");
    const std::string key = definition.key;
    owned(ctx, key);
    std::vector<std::string> items;
    items.reserve(definition.count);
    for (uint32_t i = 0; i < definition.count; ++i) {
        require(definition.items[i], "Missing item group member");
        reference(ctx, definition.items[i]);
        items.emplace_back(definition.items[i]);
    }
    require(ctx.pendingItemGroups.emplace(key, std::move(items)).second, "Duplicate item group: " + key);
    m_definitionSources.try_emplace({"item_groups", key}, m_info[ctx.index].manifest.id + " / C SDK");
}

void PluginManager::recipeV1(MC_PluginContext& ctx, const MC_RecipeDefinitionV1& definition) {
    require(definition.size >= sizeof(definition) && definition.key && definition.output &&
            definition.kind <= MC_RECIPE_FURNACE && definition.count >= 1 && definition.count <= 64 &&
            definition.ingredient_count >= 1 && definition.ingredient_count <= MC_MAX_RECIPE_INGREDIENTS,
            "Invalid recipe descriptor");
    const std::string key = definition.key;
    owned(ctx, key);
    reference(ctx, definition.output);
    const bool shaped = definition.kind == MC_RECIPE_SHAPED;
    const bool furnace = definition.kind == MC_RECIPE_FURNACE;
    if (shaped) {
        require(definition.width >= 1 && definition.width <= 3 &&
                definition.height >= 1 && definition.height <= 3 &&
                definition.ingredient_count == definition.width * definition.height && definition.mirror <= 1,
                "Invalid shaped recipe dimensions or mirror flag");
    } else {
        require(!definition.width && !definition.height && !definition.mirror,
                "Only shaped recipes accept dimensions or mirroring");
    }
    if (furnace) {
        require(definition.ingredient_count == 1 && definition.cook_ticks > 0 &&
                definition.cook_ticks <= UINT16_MAX && definition.experience_milli <= UINT16_MAX,
                "Invalid furnace input count, cook duration or experience");
    } else {
        require(!definition.cook_ticks && !definition.experience_milli,
                "Only furnace recipes accept cook duration or experience");
    }

    MC_PluginContext::PendingRecipe recipe{{}, definition.output, definition.kind, definition.count,
        definition.width, definition.height, definition.mirror, definition.cook_ticks, definition.experience_milli};
    bool hasIngredient = false;
    for (size_t i = 0; i < recipe.ingredients.size(); ++i) {
        const auto* ingredient = definition.ingredients[i];
        if (i >= definition.ingredient_count) {
            require(!ingredient, "Ingredient past ingredient_count");
            continue;
        }
        if (!ingredient) {
            require(shaped, "Only shaped recipes accept empty cells");
            continue;
        }
        const bool group = ingredient[0] == '#';
        require(!group || !furnace, "Furnace input must be one concrete item");
        reference(ctx, group ? ingredient + 1 : ingredient);
        recipe.ingredients[i] = ingredient;
        hasIngredient = true;
    }
    require(hasIngredient, "A recipe needs at least one ingredient");
    queueRecipe(ctx, key, std::move(recipe));
}

void PluginManager::queueRecipe(MC_PluginContext& ctx, const std::string& key,
                                MC_PluginContext::PendingRecipe recipe) {
    const auto& state = content();
    require(!state.crafting.count(key) && !state.smelting.count(key) &&
            !state.craftingV1.count(key) && !state.smeltingV1.count(key) &&
            !state.workstationRecipes.count(key) &&
            ctx.pendingRecipes.emplace(key, std::move(recipe)).second, "Duplicate recipe: " + key);
    m_definitionSources.try_emplace({"recipes", key}, m_info[ctx.index].manifest.id + " / C SDK");
}

void PluginManager::brewingRecipe(MC_PluginContext& ctx, const MC_BrewingRecipeV2& definition) {
    require(definition.size >= sizeof(definition) && definition.key && definition.bottle &&
            definition.reagent && definition.output, "Invalid brewing recipe descriptor");
    const std::string key = definition.key;
    owned(ctx, key);
    reference(ctx, definition.output);
    for (const auto* input : {definition.bottle, definition.reagent})
        reference(ctx, input[0] == '#' ? input + 1 : input);
    queueRecipe(ctx, key, {{definition.bottle, definition.reagent}, definition.output,
                          BREWING, 1, 0, 0, 0, 0, 0});
}

void PluginManager::smithingRecipe(MC_PluginContext& ctx, const MC_SmithingRecipeV2& definition) {
    require(definition.size >= sizeof(definition) && definition.key && definition.template_item &&
            definition.base && definition.addition && definition.output &&
            definition.count >= 1 && definition.count <= 64 && definition.preserve_base <= 1,
            "Invalid smithing recipe descriptor");
    const std::string key = definition.key;
    owned(ctx, key);
    reference(ctx, definition.output);
    for (const auto* input : {definition.template_item, definition.base, definition.addition})
        reference(ctx, input[0] == '#' ? input + 1 : input);
    queueRecipe(ctx, key, {{definition.template_item, definition.base, definition.addition},
                          definition.output, SMITHING, definition.count, 0, 0, 0, 0, 0,
                          definition.preserve_base != 0});
}

void PluginManager::loadRecipeData(MC_PluginContext& ctx, const Json& data) {
    if (data.has("item_groups")) {
        const auto& groups = data.at("item_groups");
        require(groups.type == Json::Type::Array, "Item groups must be an array");
        for (const auto& group : groups.array) {
            const auto key = group.at("key").text();
            const auto& values = group.at("items");
            require(values.type == Json::Type::Array && values.array.size() <= MC_MAX_ITEM_GROUP_MEMBERS,
                    values.source + ": Expected an item group member array");
            std::vector<const char*> items;
            items.reserve(values.array.size());
            for (const auto& item : values.array) {
                require(item.type == Json::Type::String, item.source + ": Expected item key");
                items.push_back(item.string.c_str());
            }
            itemGroup(ctx, {sizeof(MC_ItemGroupV1), key.c_str(), items.data(), static_cast<uint32_t>(items.size())});
        }
    }
    if (!data.has("recipes")) return;
    const auto& recipes = data.at("recipes");
    require(recipes.type == Json::Type::Array, "Recipes must be an array");
    for (const auto& json : recipes.array) {
        if (!json.has("type")) continue;
        for (const auto* field : {"operation", "target", "smelting", "output", "count"})
            require(!json.has(field), std::string("Typed recipe cannot use legacy field ") + field);

        MC_RecipeDefinitionV1 definition{};
        definition.size = sizeof(definition);
        const auto type = json.at("type").text();
        const auto key = json.at("key").text();
        definition.key = key.c_str();
        const auto& result = json.at("result");
        const auto output = result.at("item").text();
        definition.output = output.c_str();
        definition.count = number(result, "count", 1);

        if (type == "brewing" || type == "smithing") {
            const auto& ingredients = json.at("ingredients");
            requireFields(result, {"item", "count"});
            if (type == "brewing") {
                requireFields(json, {"key", "type", "ingredients", "result"});
                requireFields(ingredients, {"bottle", "reagent"});
                require(definition.count == 1, result.source + ": Brewing result count must be one");
                const auto bottle = ingredients.at("bottle").text(), reagent = ingredients.at("reagent").text();
                brewingRecipe(ctx, {sizeof(MC_BrewingRecipeV2), key.c_str(), bottle.c_str(),
                                    reagent.c_str(), output.c_str()});
            } else {
                requireFields(json, {"key", "type", "ingredients", "result", "preserve_base"});
                requireFields(ingredients, {"template", "base", "addition"});
                const auto pattern = ingredients.at("template").text(), base = ingredients.at("base").text(),
                           addition = ingredients.at("addition").text();
                smithingRecipe(ctx, {sizeof(MC_SmithingRecipeV2), key.c_str(), pattern.c_str(), base.c_str(),
                                     addition.c_str(), output.c_str(), definition.count,
                                     json.flag("preserve_base", false) ? 1u : 0u});
            }
            continue;
        }

        if (type == "shaped") definition.kind = MC_RECIPE_SHAPED;
        else if (type == "shapeless") definition.kind = MC_RECIPE_SHAPELESS;
        else if (type == "furnace") definition.kind = MC_RECIPE_FURNACE;
        else throw std::runtime_error("Unknown recipe type: " + type);

        if (definition.kind == MC_RECIPE_SHAPED) {
            definition.width = number(json, "width", 0);
            definition.height = number(json, "height", 0);
            definition.mirror = json.flag("mirror", true);
        } else {
            require(!json.has("width") && !json.has("height") && !json.has("mirror"),
                    "Only shaped recipes accept width, height or mirroring");
        }
        if (definition.kind == MC_RECIPE_FURNACE) {
            definition.cook_ticks = number(json, "cook_ticks", 200);
            definition.experience_milli = number(json, "experience_milli", 0);
        } else {
            require(!json.has("cook_ticks") && !json.has("experience_milli"),
                    "Only furnace recipes accept cook duration or experience");
        }

        const auto& ingredients = json.at("ingredients");
        require(ingredients.type == Json::Type::Array && ingredients.array.size() <= MC_MAX_RECIPE_INGREDIENTS,
                ingredients.source + ": Expected a recipe ingredient array");
        definition.ingredient_count = static_cast<uint32_t>(ingredients.array.size());
        for (size_t i = 0; i < ingredients.array.size(); ++i) {
            const auto& entry = ingredients.array[i];
            if (entry.type == Json::Type::Null) continue;
            require(entry.type == Json::Type::String, entry.source + ": Expected item or group key");
            definition.ingredients[i] = entry.string.c_str();
        }
        recipeV1(ctx, definition);
    }
}

void PluginManager::resolveRecipes(MC_PluginContext& ctx) {
    auto& state = mutableContentState();
    for (const auto& [key, members] : ctx.pendingItemGroups) {
        validateDefinition("item_groups", key, [&] {
            std::vector<ItemId> ids;
            ids.reserve(members.size());
            for (size_t i = 0; i < members.size(); ++i)
                ids.push_back(recipeItem(members[i], "items/" + std::to_string(i)));
            std::sort(ids.begin(), ids.end());
            require(std::adjacent_find(ids.begin(), ids.end()) == ids.end(), "Duplicate item group member");
            state.networkDescription["item-group/" + key] = nlohmann::json(stableKeys(ids)).dump();
            state.itemGroups.emplace(key, std::move(ids));
        });
    }
    for (const auto& [key, recipe] : ctx.pendingRecipes) {
        validateDefinition("recipes", key, [&] {
            const ItemStack output{recipeItem(recipe.output, "result/item"), static_cast<uint8_t>(recipe.count)};
            require(output.count <= getItemProps(output.id).maxStack, "result/count exceeds stack limit");
            const auto result = nlohmann::json::array({itemKey(output.id), output.count});
            if (recipe.kind == BREWING || recipe.kind == SMITHING) {
                WorkstationRecipe workstation{{}, output, recipe.kind == BREWING, recipe.preserveBase};
                const std::span<const char* const> roles = workstation.brewing
                    ? std::span<const char* const>(BREWING_ROLES) : std::span<const char* const>(SMITHING_ROLES);
                auto ingredients = nlohmann::json::array();
                for (size_t i = 0; i < roles.size(); ++i) {
                    workstation.ingredients[i] = ingredientItems(state, recipe.ingredients[i],
                                                                 std::string("ingredients/") + roles[i]);
                    ingredients.push_back(stableKeys(workstation.ingredients[i]));
                }
                validateWorkstation(workstation);
                state.networkDescription[(workstation.brewing ? "brewing-v2/" : "smithing-v2/") + key] =
                    nlohmann::json::array({ingredients, result, workstation.preserveBase}).dump();
                state.workstationRecipes.emplace(key, std::move(workstation));
                return;
            }
            if (recipe.kind == MC_RECIPE_FURNACE) {
                const auto input = recipeItem(recipe.ingredients[0], "ingredients/0");
                state.smeltingV1.emplace(key, SmeltingRecipe{input, output, static_cast<uint16_t>(recipe.cookTicks),
                    static_cast<uint16_t>(recipe.experienceMilli)});
                state.networkDescription["smelting-v1/" + key] =
                    nlohmann::json::array({itemKey(input), result, recipe.cookTicks, recipe.experienceMilli}).dump();
                return;
            }

            auto choices = std::make_shared<CraftingIngredients>();
            auto ingredients = nlohmann::json::array();
            for (size_t i = 0; i < recipe.ingredients.size(); ++i) {
                const auto& entry = recipe.ingredients[i];
                if (entry.empty()) {
                    ingredients.push_back(nullptr);
                } else if (entry.front() == '#') {
                    (*choices)[i] = ingredientItems(state, entry, "ingredients/" + std::to_string(i));
                    ingredients.push_back(entry);
                } else {
                    const auto item = recipeItem(entry, "ingredients/" + std::to_string(i));
                    (*choices)[i].push_back(item);
                    ingredients.push_back(itemKey(item));
                }
            }
            CraftingRecipe crafting;
            crafting.width = static_cast<uint8_t>(recipe.width);
            crafting.height = static_cast<uint8_t>(recipe.height);
            crafting.allowMirror = recipe.mirror != 0;
            crafting.allowPlankVariants = false;
            crafting.shapeless = recipe.kind == MC_RECIPE_SHAPELESS;
            crafting.output = output;
            crafting.ingredientChoices = std::move(choices);
            state.craftingV1.emplace(key, std::move(crafting));
            state.networkDescription["crafting-v1/" + key] =
                nlohmann::json::array({recipe.kind, recipe.width, recipe.height, recipe.mirror, ingredients, result}).dump();
        });
    }
    ctx.pendingItemGroups.clear();
    ctx.pendingRecipes.clear();
}

void PluginManager::indexWorkstationRecipes() {
    auto& state = mutableContentState();
    for (const auto& [key, recipe] : state.workstationRecipes) {
        auto& index = recipe.brewing ? state.brewingIndex : state.smithingIndex;
        for (size_t slot = 0; slot < recipe.ingredients.size(); ++slot) {
            const auto& items = recipe.ingredients[slot];
            index.slots[slot].insert(items.begin(), items.end());
        }
        for (auto item : recipe.ingredients[recipe.brewing ? 0 : 1])
            index.byPrimary[item].push_back(key);
    }
}
} // namespace Plugins
