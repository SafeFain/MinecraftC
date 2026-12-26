# Saves and commands

## Data locations

| Platform | Default save directory |
|---|---|
| Windows | `%APPDATA%\MinecraftC\saves` |
| macOS | `~/Library/Application Support/MinecraftC/saves` |
| Linux | `$XDG_DATA_HOME/minecraftc/saves`, or `~/.local/share/minecraftc/saves` |
| Android / iOS | Application-private preference directory |

On desktop, an existing `saves/` in the launch directory takes precedence and
that launch directory becomes the user-data root. Otherwise, user data is the parent
of the default save directory above. Mobile paths come from SDL preferences.
Assets are read-only and resolved separately from the executable or package.

| Relative to the data root | What to look for |
|---|---|
| `saves/options.txt` | Graphics, sound, language and [device profiles](controls.md#local-profiles) |
| `saves/<world>/` | World metadata, partitions, dimension data and guest profiles under `players/` |
| `saves/.plugin-recovery/` | Staged conversions and retained originals |
| `lan-identity` | Local identity and credential for rejoining a host |
| `mods/`, `plugins.json`, `config/plugins/` | Installed packages, enable switches and plugin configuration |
| `minecraftc.log` | Optional log when file output is enabled at build time |
| `performance/` | Desktop [capture reports](performance.md#retrieve-and-compare-results). Mobile exports have separate destinations. |

To copy a world, close it first and copy the entire world directory. A chunk
file alone omits the metadata, player state and other partitions. Keep the
matching gameplay packages and their configuration available. Keep identity
files private when sharing a save or diagnostic report.

## Compatibility and recovery

Check these versions separately when diagnosing a refused load or connection.

| Data | Accepted versions | What a mismatch means |
|---|---|---|
| World storage | **v27 only** | Earlier and future headers remain listed as incompatible. Opening never migrates them. |
| Global generation | **v23 only** | A readable save header cannot override a different terrain version. Native Nether uses v1 and optional Heaven uses v9. |
| Gameplay plugins | Saved requirements and generation selections | Review the local recovery options below. LAN admission stays strict. |
| LAN wire format | **v12**, entity batch schema 3 | Peers must also match the game and generation versions. |
| Guest profile and local LAN identity | Read v5, v6 or v7, write **v7** | Earlier formats are refused. Profile compatibility does not make an old world playable. |
| Client settings | Current format 27 | Older settings use the [controls backup procedure](controls.md#local-profiles). |

The application release number in `VERSION` is independent of these formats.
[World checkpoints](block-updates.md#checkpoints-and-recovery) preserve scheduled
work and simulation state. Lighting, meshes and navigation paths are rebuilt.

A missing, extra or changed gameplay plugin can trigger a local compatibility
warning. Cancel is the default. Review the listed versions, fingerprints, content,
dimensions and generation selections before choosing recovery:

- **Back Up and Enter Anyway** converts a staged copy and retains the complete
  original at the backup location shown after completion.
- **Enter Without Backup** uses the same conversion, then discards the original
  after publication succeeds. Removed content cannot be restored by this option.

Missing blocks become air; unavailable items/entities and dimensions are removed.
A missing active dimension returns the player to the Overworld. Available container
contents are preserved; derived caches rebuild. Plugin-private files and LAN
profiles keep their own compatibility rules. Recovery cannot bypass corrupt data
or unsupported save/generation versions. See [full recovery rules](plugins.md#saves-and-limits).

Visual-only packages may differ between peers. See [LAN play](lan-multiplayer.md)
for admission, profile and replication details.

## Commands

T opens chat; `/` opens a command. Tab/Shift+Tab cycle completions.
Built-in commands other than help require cheats, including queries.
In LAN games the host runs these commands. `/help` lists commands and `/help gamerule [<rule>]` describes rules.

| Command | Purpose |
|---|---|
| `/gamemode <mode>` | 0 Survival, 1 Creative, 3 Spectator |
| `/tp <x> <y> <z>` | Teleport to numeric coordinates |
| `/time set day`, `/time set night` | Change the time preset |
| `/weather <type>` | Choose `clear`, `rain` or `thunder` |
| `/enchant <targets> <enchantment> [level]` | Apply a compatible [enchantment](enchanting.md) to selected equipment |
| `/give <item_name> [1..64]` | Give an item |
| `/experience`, `/xp` | Add, set or query player points/levels; see [experience](experience.md) |
| `/gamerule <rule> [<value>]` | Query or set a world rule |
| `/locate biome <biome>` | Find a biome |
| `/locate structure <structure>` | Find a built-in or `namespace:structure` target in the active dimension |
| `/dimension list`, `/dimension <key>` | List or travel to registered dimensions |

For example, select an iron sword and run `/enchant @s sharpness 2`.
The target can be `@s`, `@a` or an online nickname. Empty hands, books,
unsupported items and conflicting enchantments are skipped.

The day/night cycle defaults to 1200 seconds. Set it per world with
`/gamerule DayNightDuration 1200`. Registered dimensions may override time policies.
See [game rules and limitations](game-rules.md), [structure names](project-features.md#overworld-structures-generation-v18)
and [plugin commands](plugins.md#lan-multiplayer-and-abi-1-extension).
