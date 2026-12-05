#include <minecraftc/recipes.h>
#include <stddef.h>

static int32_t load(const MC_Host* host, MC_PluginContext* context) {
    if (host->size < offsetof(MC_Host, query_extension) + sizeof(host->query_extension))
        return -1;
    if (!host->query_extension)
        return -1;
    const MC_RecipesV2* workstations = host->query_extension(context, MC_RECIPES_EXTENSION, 2);
    if (!workstations || workstations->size < sizeof(*workstations) || workstations->version != 2)
        return -1;
    const MC_RecipesV1* recipes = workstations->v1;
    if (!recipes || recipes->size < sizeof(*recipes) || recipes->version != 1)
        return -1;

    const MC_RecipeDefinitionV1 blank = {
        .size = sizeof(blank),
        .kind = MC_RECIPE_SHAPELESS,
        .key = "recipe_demo:blank",
        .ingredients = {"#recipe_demo:stone", "minecraftc:flint"},
        .ingredient_count = 2,
        .output = "recipe_demo:blank",
        .count = 1
    };
    const char* members[] = {"minecraftc:diorite", "minecraftc:granite"};
    const MC_ItemGroupV1 stones = {sizeof(stones), "recipe_demo:stone", members, 2};
    const MC_RecipeDefinitionV1 tile = {
        .size = sizeof(tile),
        .kind = MC_RECIPE_FURNACE,
        .key = "recipe_demo:tile",
        .ingredients = {"recipe_demo:blank"},
        .ingredient_count = 1,
        .output = "recipe_demo:tile",
        .count = 1,
        .cook_ticks = 100,
        .experience_milli = 1000
    };
    const MC_BrewingRecipeV2 tonic = {sizeof(tonic), "recipe_demo:tonic",
        "minecraftc:water_bottle", "#recipe_demo:stone", "recipe_demo:tonic"};
    const MC_BrewingRecipeV2 refine = {sizeof(refine), "recipe_demo:refine_tonic",
        "recipe_demo:tonic", "#recipe_demo:stone", "minecraftc:healing_potion"};
    const MC_SmithingRecipeV2 press = {sizeof(press), "recipe_demo:press_tile",
        "minecraftc:flint", "recipe_demo:blank", "#recipe_demo:stone", "recipe_demo:tile", 2, 0};
    const MC_SmithingRecipeV2 upgrade = {sizeof(upgrade), "recipe_demo:upgrade_pickaxe",
        "minecraftc:flint", "minecraftc:iron_pickaxe", "#recipe_demo:stone", "minecraftc:diamond_pickaxe", 1, 1};
    if (recipes->register_recipe(context, &blank) ||
        recipes->register_recipe(context, &tile) ||
        workstations->register_brewing(context, &tonic) ||
        workstations->register_brewing(context, &refine) ||
        workstations->register_smithing(context, &press) ||
        workstations->register_smithing(context, &upgrade))
        return -1;
    return recipes->register_item_group(context, &stones);
}

static const MC_Plugin plugin = {sizeof(plugin), MC_PLUGIN_ABI, "recipe_demo", "1.0.0", load, NULL};

MC_PLUGIN_EXPORT const MC_Plugin* MCPlugin_Query(uint32_t abi) {
    return abi == MC_PLUGIN_ABI ? &plugin : NULL;
}
