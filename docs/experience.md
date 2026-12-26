# Experience

MinecraftC follows Java 1.21.11's experience foundation. Levels do not increase
damage or health. Spend levels at an [enchanting table or anvil](enchanting.md).
Mending can divert orb points into equipment repairs before the remainder
reaches the bar. Direct command grants bypass Mending.

## Levels and orbs

The Survival HUD displays a green progress bar and the level above the hotbar.
The next level costs `2L+7` points at levels 0–15, `5L−38` at 16–30, and `9L−158`
at 31 and above. Level 16 requires 352 points; level 30 requires 1395.
Creative players can collect and retain experience with the HUD hidden;
Spectators and dead players cannot attract or collect orbs.

Orbs fall, bounce, follow nearby eligible players within eight blocks, respond
to flowing water and disappear after five loaded minutes. Fire, lava and
explosions can destroy them. Equal-value orbs merge with a remaining pickup
count, preserving both total experience and the ten-pickups-per-second rate.
Their value, count, position, motion, health and age persist with chunk entities.
Only loaded simulation time advances age. Any eligible player may collect an orb.

## Sources and death

| Source | Experience points |
|---|---|
| Coal ore | 0–2, with a suitable pickaxe |
| Lapis ore, including deepslate | 2–5 |
| Redstone ore, including lit and deepslate states | 1–5 |
| Diamond ore | 3–7, with a suitable pickaxe |
| Nether quartz ore | 2–5, with a suitable pickaxe |
| Nether gold ore | 0–1, with a suitable pickaxe |
| Native spawners | 15–43 |
| Cows, pigs, sheep, chickens and Striders | 1–3 for adults, 0 for babies |
| Zombies, zombie villagers and zombified piglins | 5 for adults, 12 for babies |
| Most existing hostile mobs / Blastlings | 5 |
| Blazes / Piglin Brutes | 10 / 20 |
| Slimes and Magma Cubes | 1, 2 or 4 according to size, independently for each killed cube |
| Villagers / Iron Golems | 0 |
| Successful fishing catch | 1–6 |
| Successful villager trade | 3–6; 8–11 when it raises the villager's level |

Ore rewards require a tool that yields drops. Silk Touch suppresses ore
experience. See [reward rules](../src/game/ExperienceRewards.h).

Mob experience requires a registered player hit during the preceding five
seconds; angered Zombified Piglins retain their native exception. Environmental
deaths without player credit and natural despawns give none. `mob_drops` controls
mob rewards; `block_drops` controls mined-block rewards. Plugin-only mobs and ores
default to zero experience.

Furnaces bank experience by completed recipe. Taking any result by an accepted
inventory operation releases the bank once; breaking or exploding the furnace
also releases it. Failed, full-inventory and replayed operations cannot claim it.
Whole points are awarded and each recipe's fractional remainder is rounded
probabilistically. Existing recipes use Java values, including 0.1 for stone and
glass, 0.35 for cooked food, 0.7 for iron, 1 for gold/cactus, and 2 for ancient
debris. [Plugin furnace recipes](plugins.md#item-groups-and-typed-recipes) use
`experience_milli` with a default of zero. For example, 500 banks half a
point per completed operation before rounding.

On death, `keep_inventory=true` retains all experience. Otherwise the player's
experience resets and `min(7 × level, 100)` points drop in the death dimension.
Experience belongs to the player across dimension travel and game-mode changes.

## Commands and compatibility

```
/experience add <targets> <amount> [points|levels]
/experience set <targets> <amount> [points|levels]
/experience query <player> points|levels
```

`/xp` is an alias. Targets support `@s`, `@a` and exact online nicknames; queries
require one player. Points are the default unit. Adding accepts signed 32-bit
amounts; setting requires a nonnegative integer. Setting points cannot reach the
next level. Changing levels preserves the bar's fraction; subtraction clamps at
zero. Arithmetic saturates at the supported Java-scale level limit 238609312.
Commands require cheats and remain host-only in LAN games.

Worlds require save v27 and generation v23. Player profiles use v7 and LAN uses v12. See [equipment progression](enchanting.md) for Mending and component persistence.

The host owns rewards and pickup. Guest snapshots carry their own experience and
sound sequences; clients cannot request an experience grant or claim the same
orb twice. Guest experience persists on save, disconnect and reconnection.

The orb sprite and synthesized sounds are original procedural assets. No Mojang
textures or audio are distributed. Gameplay reference: [Minecraft Wiki](https://minecraft.wiki/w/Experience).
