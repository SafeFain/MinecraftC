#pragma once

#include "game/InventoryTransaction.h"
#include "world/BlockEntityLogic.h"

extern "C" const MC_Plugin* mc_content_query_recipe_fixture(uint32_t);

namespace RecipePluginIntegration {
inline void install(const std::filesystem::path& source, const std::filesystem::path& profile) {
    write(profile / "plugins.json", R"({"official_heaven":false,"official_natural_textures":false})");
    std::filesystem::create_directories(profile / "mods");
    std::filesystem::copy(source, profile / "mods/recipe_demo", std::filesystem::copy_options::recursive);
}

inline auto description() {
    const auto& network = Plugins::content().networkDescription;
    std::array result{
        network.at("item-group/recipe_demo:stone"),
        network.at("crafting-v1/recipe_demo:blank"),
        network.at("smelting-v1/recipe_demo:tile"),
        network.at("brewing-v2/recipe_demo:tonic"),
        network.at("brewing-v2/recipe_demo:refine_tonic"),
        network.at("smithing-v2/recipe_demo:press_tile"),
        network.at("smithing-v2/recipe_demo:upgrade_pickaxe")};
    return result;
}

inline void crafting() {
    const auto blank = Plugins::resolveItem("recipe_demo:blank");
    const auto& recipes = craftingRecipes();
    const auto& typed = Plugins::content().craftingV1;
    for (const auto stone : {ItemId::GRANITE, ItemId::DIORITE}) {
        std::array<ItemId, 9> grid{};
        grid[0] = ItemId::FLINT;
        grid[3] = stone;
        const auto* result = findCraftingRecipe(grid, 2, 2);
        require(result && result->output.id == blank, "Shapeless 2x2 did not match alternative");
    }

    std::array<ItemId, 9> mirrored{};
    mirrored[0] = ItemId::DIAMOND;
    mirrored[2] = ItemId::DIORITE;
    mirrored[4] = ItemId::FLINT;
    const auto* shaped = findCraftingRecipe(mirrored, 3, 3);
    require(shaped && shaped->output.id == ItemId::GOLD_INGOT, "Mirrored 3x3 did not match");
    require(!findCraftingRecipe(mirrored, 2, 2), "Three-wide recipe matched 2x2");
    mirrored[1] = ItemId::STONE;
    require(!findCraftingRecipe(mirrored, 3, 3), "Shaped recipe accepted an occupied empty cell");

    const auto& flex = typed.at("recipe_extra:flex");
    InventoryModel inventory;
    inventory.slot(0) = {ItemId::GRANITE, 2};
    inventory.slot(1) = {ItemId::DIORITE, 1};
    require(inventory.slot(1).components.setCustomName("Keep this name"), "Component fixture setup failed");
    const auto found = std::ranges::find_if(recipes, [&](const CraftingRecipe& recipe) {
        return recipe.ingredientChoices == flex.ingredientChoices;
    });
    require(found != recipes.end(), "Typed recipe missing from recipe book");
    InventoryTransaction window;
    InventoryAction action;
    action.sequence = 1;
    action.revision = window.revision();
    action.operation = InventoryOperation::FillRecipe;
    action.argument = static_cast<uint16_t>(found - recipes.begin());
    require(window.apply(inventory, action, {}).accepted, "Authoritative overlapping recipe fill failed");
    require(window.crafting()[0].components.customName() == "Keep this name" &&
            window.crafting()[1].id == ItemId::GRANITE && window.crafting()[2].id == ItemId::GRANITE,
            "Overlapping ingredients were assigned incorrectly or lost components");
    action.sequence++;
    action.revision = window.revision();
    action.operation = InventoryOperation::QuickMove;
    action.slot = {InventoryArea::Output, 0};
    require(window.apply(inventory, action, {}).accepted && inventory.count(ItemId::EMERALD) == 1,
            "Quick craft did not consume overlapping ingredients");

    std::array<ItemStack, 9> blocked{};
    blocked[0] = {ItemId::STONE, 1};
    for (size_t i = 0; i < InventoryModel::STORAGE_SIZE; ++i) inventory.slot(i) = {ItemId::COAL, 64};
    inventory.slot(0) = {ItemId::GRANITE, 64};
    inventory.slot(1) = {ItemId::FLINT, 64};
    const auto before = inventory.storage();
    const auto gridBefore = blocked;
    require(!fillCraftingRecipe(typed.at("recipe_demo:blank"), inventory, blocked, 2, 2) &&
            inventory.storage() == before && blocked == gridBefore, "Full recipe-book fill mutated storage");
}

inline void smelting(const std::filesystem::path& worldRoot) {
    const auto blank = Plugins::resolveItem("recipe_demo:blank");
    const auto tile = Plugins::resolveItem("recipe_demo:tile");
    BlockEntity furnace;
    furnace.type = BlockEntityType::Furnace;
    require(containerAccepts(furnace, 0, blank), "Furnace input rejected typed recipe");
    furnace.input = {blank, 1};
    furnace.fuel = {ItemId::COAL, 1};
    for (int i = 0; i < 99; ++i) tickFurnace(furnace);
    require(furnace.output.empty() && furnace.furnaceExperience.empty(), "Incomplete smelt awarded output or XP");
    tickFurnace(furnace);
    require(furnace.input.empty() && furnace.output.id == tile &&
            furnace.furnaceExperience.at("recipe_demo:tile") == 1000, "Furnace did not bank recipe XP");

    SaveStore store(worldRoot);
    WorldMetadata metadata;
    metadata.displayName = "Recipe experience";
    metadata.generationVersion = WorldGenContext::GENERATION_VERSION;
    store.saveMetadata(metadata);
    store.saveBlockEntities(0, 0, {{7, furnace}});
    furnace = SaveStore(worldRoot).loadBlockEntities(0, 0).at(0).value;
    const auto pending = furnace.furnaceExperience;
    InventoryTransaction window;
    InventoryModel inventory;
    InventoryContext context;
    context.container = &furnace;
    InventoryAction action;
    action.sequence = 1;
    action.revision = window.revision();
    action.operation = InventoryOperation::QuickMove;
    action.slot = {InventoryArea::Container, 2};
    const auto result = window.apply(inventory, action, context);
    require(result.accepted && pending.size() == 1 && result.furnaceExperience == pending &&
            furnace.furnaceExperience.empty() && inventory.count(tile) == 1, "Persisted experience was not claimed");
    require(window.apply(inventory, action, context).furnaceExperience.empty(), "Replayed smelting claim paid again");

    for (size_t i = 0; i < BlockEntity::MAX_FURNACE_EXPERIENCE_RECIPES; ++i)
        furnace.furnaceExperience.emplace("recipe_test:" + std::to_string(i), 1);
    furnace.input = {blank, 1};
    furnace.burnRemaining = 2;
    furnace.cookProgress = 99;
    tickFurnace(furnace);
    require(furnace.furnaceExperience.size() == BlockEntity::MAX_FURNACE_EXPERIENCE_RECIPES &&
            furnace.furnaceExperience.at("recipe_test:0") == 1001, "Full XP ledger lost overflow reward");
    store.saveBlockEntities(0, 0, {{7, furnace}});
}

inline void brewing(const std::filesystem::path& world, const std::filesystem::path& recovery) {
    const auto tonic = Plugins::resolveItem("recipe_demo:tonic");
    BlockEntity stand;
    stand.type = BlockEntityType::BrewingStand;
    stand.chest[0] = {ItemId::WATER_BOTTLE, 1};
    stand.chest[1] = {tonic, 1};
    stand.chest[2] = {ItemId::AWKWARD_POTION, 1};
    stand.chest[3] = {ItemId::DIORITE, 2};
    stand.chest[4] = {ItemId::BLAZE_POWDER, 1};
    require(containerAccepts(stand, 0, tonic) && containerAccepts(stand, 3, ItemId::DIORITE) &&
            !containerAccepts(stand, 0, ItemId::DIORITE) && !containerAccepts(stand, 4, ItemId::DIORITE),
            "Brewing slot roles did not include exactly the declared additions");
    for (int tick = 0; tick < BREWING_TICKS - 1; ++tick) tickBrewingStand(stand);
    require(stand.cookProgress == 399 && stand.chest[0].id == ItemId::WATER_BOTTLE &&
            stand.chest[3].count == 2 && stand.chest[4].count == 1, "Incomplete batch consumed ingredients");

    SaveStore store(world);
    store.saveBlockEntities(0, 0, {{7, stand}});
    auto restored = store.loadBlockEntities(0, 0).at(0).value;
    require(restored.cookProgress == 399 && restored.cookTotal == 400 &&
            restored.input == ItemStack{ItemId::DIORITE, 1} && restored.chest == stand.chest,
            "Plugin brew progress did not survive normal reload");
    require(tickBrewingStand(restored) && restored.cookProgress == 0 && restored.chest[0].id == tonic &&
            restored.chest[1].id == ItemId::HEALING_POTION && restored.chest[2].id == ItemId::AWKWARD_POTION &&
            restored.chest[3].count == 1 && restored.chest[4].empty() && restored.burnRemaining == 19,
            "Mixed batch failed to transform matching bottles exactly once and debit one charge");
    SaveStore(world, SaveReadPolicy::RecoverPlugins).recoverFileTo("block_entities/b.0.0.bin", recovery);
    restored = SaveStore(recovery).loadBlockEntities(0, 0).at(0).value;
    require(restored.cookProgress == 0 && restored.input.empty() && restored.chest == stand.chest &&
            restored.burnRemaining == stand.burnRemaining, "Recovery did not reset only brewing progress");

    auto changed = stand;
    changed.chest[0] = {tonic, 1};
    tickBrewingStand(changed);
    require(changed.chest[0].id == ItemId::HEALING_POTION && changed.cookProgress == 0,
            "Changing a bottle incorrectly reset an otherwise valid batch");
    changed = stand;
    changed.chest[3] = {ItemId::GRANITE, 2};
    tickBrewingStand(changed);
    require(changed.cookProgress == 1 && changed.chest[0].id == ItemId::WATER_BOTTLE,
            "Replacing reagent with another group member kept old progress");
    changed = stand;
    changed.chest[4].clear();
    tickBrewingStand(changed);
    require(changed.cookProgress == 0 && changed.input.empty() && changed.chest[3].count == 2,
            "Removing fuel kept progress or consumed reagent");
    changed = stand;
    changed.chest[0].clear();
    changed.chest[1].clear();
    tickBrewingStand(changed);
    require(changed.cookProgress == 0 && changed.input.empty() && changed.chest[3].count == 2,
            "Removing all matching bottles did not reset progress");

    for (const auto& [reagent, expected] : {std::pair{ItemId::NETHER_WART, ItemId::AWKWARD_POTION},
                                           std::pair{ItemId::FLINT, ItemId::HEALING_POTION}}) {
        changed = stand;
        changed.chest[3] = {reagent, 1};
        changed.input = {reagent, 1};
        tickBrewingStand(changed);
        require(changed.chest[0].id == expected, "Built-in brewing or recipe-key priority changed");
    }
}

inline void smithing(const std::filesystem::path& world) {
    const auto blank = Plugins::resolveItem("recipe_demo:blank");
    const auto tile = Plugins::resolveItem("recipe_demo:tile");
    BlockEntity table;
    table.type = BlockEntityType::SmithingTable;
    table.chest[0] = {ItemId::FLINT, 2};
    table.chest[1] = {blank, 2};
    table.chest[2] = {ItemId::GRANITE, 2};
    require(table.chest[1].components.setCustomName("Pressed"), "Smithing name fixture failed");
    require(containerAccepts(table, 0, ItemId::FLINT) && containerAccepts(table, 1, blank) &&
            containerAccepts(table, 2, ItemId::DIORITE) && !containerAccepts(table, 3, tile),
            "Smithing slot rules did not match input roles");
    tickFurnace(table);
    require(table.output == ItemStack{tile, 2}, "Smithing preview did not show a fresh two-item output");
    SaveStore store(world);
    store.saveBlockEntities(0, 1, {{7, table}});
    const auto inputs = table.chest;
    table = store.loadBlockEntities(0, 1).at(0).value;
    require(table.chest == inputs && table.output.empty() && tickFurnace(table) &&
            table.output == ItemStack{tile, 2}, "Smithing preview was not derived from persisted inputs");

    InventoryTransaction window;
    InventoryModel inventory;
    for (auto slot = size_t{}; slot < InventoryModel::STORAGE_SIZE; ++slot)
        inventory.slot(slot) = {ItemId::COAL, 64};
    InventoryContext context;
    context.container = &table;
    context.containerRevision = 9;
    InventoryAction action;
    action.operation = InventoryOperation::QuickMove;
    action.slot = {InventoryArea::Container, 3};
    action.containerRevision = context.containerRevision;
    action.sequence = 1;
    action.revision = window.revision();
    const auto before = table.chest;
    require(!window.apply(inventory, action, context).accepted && table.chest == before &&
            inventory.count(tile) == 0, "Full inventory consumed smithing inputs");
    inventory.slot(0) = {tile, 62};
    ++action.sequence;
    require(window.apply(inventory, action, context).accepted && inventory.slot(0).count == 64 &&
            table.chest[0].count == 1 && table.chest[1].count == 1 && table.chest[2].count == 1 &&
            table.output == ItemStack{tile, 2}, "Quick-move did not consume exactly one of each input");
    ++action.sequence;
    require(!window.apply(inventory, action, context).accepted && table.chest[0].count == 1,
            "Stale smithing action consumed a second set of inputs");
    ++action.sequence;
    action.revision = window.revision();
    action.operation = InventoryOperation::Drop;
    const auto dropped = window.apply(inventory, action, context);
    require(dropped.accepted && dropped.drops == std::vector<ItemStack>{{tile, 2}} &&
            table.output.empty() && table.chest[0].empty(), "Smithing drop did not atomically take one output");

    ItemStack equipment{ItemId::IRON_PICKAXE, 1, 117};
    require(equipment.components.setCustomName("Miner") &&
            equipment.components.enchantments.set(EnchantmentId::Efficiency, 2), "Equipment fixture failed");
    equipment.components.repairCost = 7;
    table.chest[0] = {ItemId::FLINT, 1};
    table.chest[1] = equipment;
    table.chest[2] = {ItemId::DIORITE, 1};
    ++action.sequence;
    action.revision = window.revision();
    action.operation = InventoryOperation::SwapOffhand;
    auto upgraded = equipment;
    upgraded.id = ItemId::DIAMOND_PICKAXE;
    require(window.apply(inventory, action, context).accepted && inventory.offhand() == upgraded,
            "Equipment upgrade did not preserve wear, name, enchantments and repair cost");
    auto native = smithingResult({ItemId::NETHERITE_UPGRADE_TEMPLATE, 1}, upgraded, {ItemId::NETHERITE_INGOT, 1});
    upgraded.id = ItemId::NETHERITE_PICKAXE;
    require(native == upgraded, "Plugin recipe displaced the built-in Netherite upgrade");
}

inline int run(const std::filesystem::path& data, const std::filesystem::path& module,
               const std::filesystem::path& staged) {
    const auto root = data.parent_path().parent_path() / "runtime";
    const std::filesystem::path assets = MINECRAFTC_SOURCE_DIR "/assets";
    const auto external = root / "data";
    install(data, external);
    const auto extra = external / "mods/recipe_extra";
    write(extra / "mod.json", R"({"id":"recipe_extra","name":"Extra","version":"1.0.0","api":1,"package_format":1,"dependencies":[{"id":"recipe_demo"}]})");
    write(extra / "item_groups/granite.json", R"({"key":"recipe_extra:granite","items":["minecraftc:granite"]})");
    write(extra / "recipes/flex.json", R"({"key":"recipe_extra:flex","type":"shapeless","ingredients":["#recipe_demo:stone","#recipe_extra:granite","minecraftc:granite"],"result":{"item":"minecraftc:emerald"}})");
    write(extra / "recipes/mirror.json", R"({"key":"recipe_extra:mirror","type":"shaped","width":3,"height":2,"ingredients":["#recipe_demo:stone",null,"minecraftc:diamond",null,"minecraftc:flint",null],"result":{"item":"minecraftc:gold_ingot"}})");
    write(extra / "recipes/first_file.json", R"({"key":"recipe_extra:z_last","type":"brewing","ingredients":{"bottle":"minecraftc:water_bottle","reagent":"minecraftc:flint"},"result":{"item":"recipe_demo:tonic"}})");
    write(extra / "recipes/last_file.json", R"({"key":"recipe_extra:a_first","type":"brewing","ingredients":{"bottle":"minecraftc:water_bottle","reagent":"minecraftc:flint"},"result":{"item":"minecraftc:healing_potion"}})");
    write(extra / "recipes/native_brew.json", R"({"key":"recipe_extra:shadow_brew","type":"brewing","ingredients":{"bottle":"minecraftc:water_bottle","reagent":"minecraftc:nether_wart"},"result":{"item":"recipe_demo:tonic"}})");
    write(extra / "recipes/native_upgrade.json", R"({"key":"recipe_extra:shadow_smith","type":"smithing","ingredients":{"template":"minecraftc:netherite_upgrade_template","base":"minecraftc:diamond_pickaxe","addition":"minecraftc:netherite_ingot"},"result":{"item":"minecraftc:gold_ingot"}})");

    const auto bad = external / "mods/recipe_bad";
    write(bad / "mod.json", R"({"id":"recipe_bad","name":"Bad","version":"1.0.0","api":1,"package_format":1})");
    write(bad / "item_groups/ok.json", R"({"key":"recipe_bad:ok","items":["minecraftc:flint"]})");
    write(bad / "recipes/invalid.json", R"({"key":"recipe_bad:missing","type":"shapeless","ingredients":["#recipe_bad:missing"],"result":{"item":"minecraftc:diamond"}})");
    const auto dependent = external / "mods/recipe_blocked";
    write(dependent / "mod.json", R"({"id":"recipe_blocked","name":"Blocked","version":"1.0.0","api":1,"package_format":1,"dependencies":[{"id":"recipe_bad"}]})");
    const auto invalidStand = external / "mods/workstation_invalid";
    write(invalidStand / "mod.json", R"({"id":"workstation_invalid","name":"Invalid stand","version":"1.0.0","api":1,"package_format":1})");
    write(invalidStand / "item_groups/bottles.json", R"({"key":"workstation_invalid:bottles","items":["minecraftc:water_bottle","minecraftc:cobblestone"]})");
    write(invalidStand / "recipes/a_valid.json", R"({"key":"workstation_invalid:a_valid","type":"brewing","ingredients":{"bottle":"minecraftc:water_bottle","reagent":"minecraftc:cobblestone"},"result":{"item":"minecraftc:healing_potion"}})");
    write(invalidStand / "recipes/z_invalid.json", R"({"key":"workstation_invalid:z_invalid","type":"brewing","ingredients":{"bottle":"#workstation_invalid:bottles","reagent":"minecraftc:granite"},"result":{"item":"minecraftc:healing_potion"}})");
    const auto invalidUpgrade = external / "mods/workstation_upgrade";
    write(invalidUpgrade / "mod.json", R"({"id":"workstation_upgrade","name":"Invalid upgrade","version":"1.0.0","api":1,"package_format":1})");
    write(invalidUpgrade / "recipes/weaker.json", R"({"key":"workstation_upgrade:weaker","type":"smithing","ingredients":{"template":"minecraftc:flint","base":"minecraftc:diamond_pickaxe","addition":"minecraftc:stone"},"result":{"item":"minecraftc:iron_pickaxe"},"preserve_base":true})");
    const auto missingDep = external / "mods/workstation_dependency";
    write(missingDep / "mod.json", R"({"id":"workstation_dependency","name":"Missing dependency","version":"1.0.0","api":1,"package_format":1})");
    write(missingDep / "recipes/link.json", R"({"key":"workstation_dependency:link","type":"brewing","ingredients":{"bottle":"minecraftc:water_bottle","reagent":"#recipe_demo:stone"},"result":{"item":"minecraftc:healing_potion"}})");
    const auto duplicate = external / "mods/workstation_duplicate";
    write(duplicate / "mod.json", R"({"id":"workstation_duplicate","name":"Duplicate recipe","version":"1.0.0","api":1,"package_format":1})");
    write(duplicate / "recipes/brew.json", R"({"key":"workstation_duplicate:reused","type":"brewing","ingredients":{"bottle":"minecraftc:water_bottle","reagent":"minecraftc:flint"},"result":{"item":"minecraftc:healing_potion"}})");
    write(duplicate / "recipes/craft.json", R"({"key":"workstation_duplicate:reused","type":"shapeless","ingredients":["minecraftc:stone"],"result":{"item":"minecraftc:flint"}})");

    Plugins::PluginManager dataManager({assets, external});
    dataManager.initialize();
    const auto expected = description();
    auto status = [&](const std::string& id) -> const Plugins::PluginInfo& {
        const auto entry = std::ranges::find_if(dataManager.plugins(), [&](const auto& plugin) {
            return plugin.manifest.id == id;
        });
        require(entry != dataManager.plugins().end(), "Missing recipe plugin status");
        return *entry;
    };
    require(!status("recipe_bad").active && status("recipe_bad").status.find("recipes/invalid.json") != std::string::npos &&
            status("recipe_bad").status.find("ingredients/0") != std::string::npos &&
            !Plugins::content().itemGroups.contains("recipe_bad:ok") &&
            !Plugins::content().networkDescription.contains("item-group/recipe_bad:ok") &&
            !status("recipe_blocked").active, "Failed recipe package left registrations or blocked diagnosis");
    require(!status("workstation_invalid").active &&
            status("workstation_invalid").status.find("ingredients/bottle") != std::string::npos &&
            !Plugins::content().workstationRecipes.contains("workstation_invalid:a_valid") &&
            !Plugins::content().networkDescription.contains("brewing-v2/workstation_invalid:a_valid") &&
            !isBrewingIngredient(ItemId::COBBLESTONE), "Failed workstation definition did not roll back");
    require(!status("workstation_upgrade").active &&
            status("workstation_upgrade").status.find("ingredients/base") != std::string::npos &&
            !status("workstation_dependency").active &&
            status("workstation_dependency").status.find("requires dependency") != std::string::npos,
            "Weaker equipment upgrade or implicit dependency was accepted");
    require(!status("workstation_duplicate").active &&
            status("workstation_duplicate").status.find("Duplicate recipe") != std::string::npos,
            "A key was reused across old and new recipe types");
    crafting();
    smelting(root / "world");
    brewing(root / "world", root / "recovered");
    smithing(root / "world");
    dataManager.shutdown();

    const auto desktop = root / "desktop";
    install(module, desktop);
    Plugins::PluginManager nativeManager({assets, desktop});
    nativeManager.initialize();
    require(description() == expected, "Native and data recipe descriptions differ");
    nativeManager.shutdown();

    auto builtins = Plugins::builtinPlugins();
    const auto stage = staged.generic_string(), assetPath = assets.generic_string();
    builtins.push_back({"recipe_demo", "Kiln Recipe Demo", "content-package-v1",
        "plugins/recipe_demo", false, true, mc_content_query_recipe_fixture, true,
        stage.c_str(), assetPath.c_str()});
    const auto compiled = root / "compiled";
    write(compiled / "plugins.json", R"({"official_heaven":false,"official_natural_textures":false})");
    Plugins::PluginManager builtinManager({assets, compiled}, {}, builtins);
    builtinManager.initialize();
    require(description() == expected, "Compiled recipe description differs");
    builtinManager.shutdown();
    std::cout << "Recipe package delivery, crafting, furnace, brewing and smithing passed\n";
    return 0;
}
}
