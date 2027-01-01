# LAN multiplayer implementation

For world and profile version requirements, see the [compatibility table](saves-and-commands.md#compatibility-and-recovery).

## Playing on a LAN

1. Load a compatible world, open Pause → Open to LAN, choose the port and room
   capacity, then open the room. The default port is TCP 25565, capacity includes
   the host, and PvP starts disabled. The host can change PvP or close the room.
2. On another installation, choose LAN Multiplayer from the main menu. Refresh
   the room list, enter a nickname, then select a compatible room with space.
   Direct connection accepts the host's numeric IPv4 or IPv6 address and port;
   IPv6 link-local addresses use a numeric scope suffix such as `%5`.
3. Wait for the selected terrain, lighting and meshes to finish loading. Escape,
   gamepad Back or the Cancel button leaves a connecting/loading session. Use
   the ordinary gameplay controls and chat. Administrative commands belong to
   the host and retain the world's normal cheats permission.

Discovery uses `_minecraftc._tcp.local.` and multicast UDP 5353. A room uses two
TCP connections on the chosen host port, separating control from terrain transfer.
Devices need a mutually reachable local network; a numeric direct connection is
available when multicast discovery is unavailable. Host pause keeps the room
running. Sending the host application to the background saves players and closes
the room; sending a client to the background leaves its session.

The local user-data `lan-identity` file supplies a persistent identity/credential.
The host keeps guest profiles under each world's `players` directory. Rejoining
restores that guest's inventory, experience, health, bed spawn and dimension positions.
Protocol/game/generation incompatibilities and mismatching gameplay plugins reject
admission. Matching gameplay plugins are supported; visual plugins may differ.

Guest profiles are independent of the world format.
A v5 profile starts with zero experience. V6 retains experience, and v7 also
stores item components, enchanting seeds and workstation inputs. The host
reads v5–v7 and writes v7. Compatible local identities retain their credentials.

## What the host replicates

Protocol v13 carries dimension keys, scoped particles, cooldowns and time
policies. Owner updates include experience, equipment and workstation previews.
Circuit changes and piston moves use [block transactions](redstone.md#pistons).
A receiver waits for every fragment before applying a split transaction.

Entity batch schema 3 transmits gaze, action timing and scale. Death records
freeze profession, level, juvenile and saddle state, so a late snapshot can
render the dying entity after its live record disappears. See the
[animation contract](entity-animation-engine.md#multiplayer).

### Player skins

Players confirm their [skin](project-features.md#player-skins) before opening or joining a room.
After admission, the host sends its appearance and any existing guest appearances on
the control stream. A guest submits one appearance with owner zero. The host assigns
the authenticated connection ID, validates the payload and forwards it to other guests.
Late joiners receive the current set. An owner ID without an appearance removes a
departed guest. Routine state snapshots never include image bytes.

Each appearance carries a preset ID, arm width flag and six outer-layer bits.
Custom outfits add exactly 16 KiB of normalized RGBA pixels. Disabled outer regions
and unused pixels are cleared. Names, file paths and original PNG metadata stay local.
The room cache survives dimension changes and is released on exit. A missing skin
uses the default model. Peers must use the same protocol. Neither local identity nor
world and guest save formats change.

## Transport and host authority

- `Platform::NetworkSocket` owns nonblocking native TCP handles. IPv4/IPv6 numeric
  connections, a dual-stack listener, bounded reads/writes and closure/error
  handling are isolated inside the native adapter. Windows links Winsock.
- `Lan::Decoder` parses fragmented/coalesced TCP frames. Protocol v13 uses a
  little-endian, 20-byte header (magic, protocol, type, length, sequence), a 1 MiB
  payload limit, a 4 MiB connection queue limit and 128 ready-frame limit.
  Scalars reject non-finite values; strings reject NUL and invalid UTF-8.
- `Lan::Host` / `Lan::Client` establish independent control and chunk streams on
  one listener port (default 25565). A random session token binds the chunk stream
  to an admitted control peer. Rooms include the host in their 2–8 player limit;
  simultaneous duplicate identities, incompatible game/generation/content
  signatures and invalid credentials are rejected before admission.
- Handshakes expire after 10 seconds; peers have a 15-second inactivity deadline
  and five-second heartbeats. Application frames use separate monotonically
  increasing counters per channel. Network polling has a per-connection 256 KiB
  I/O allowance per direction. These APIs perform no game or GPU mutation.
- `Lan::ProfileStore` stores local identity and credential plus checked,
  atomically replaced per-world player sidecars. Versions 1–4 are refused without writes.
  Each guest record contains namespaced item palettes, held
  cursor/crafting contents, independent dimension positions, beds, anchors, effects,
  game mode, survival values and inventory. Admission reads existing profiles.
  New profiles are saved only after successful admission.
- `InventoryTransaction` applies logical slot commands to authoritative storage,
  cursor, crafting and optional container data. Sequence/revision checks reject
  replays and stale windows; rejected operations leave inventory state unchanged.
  Creative access, equipment, furnace slot restrictions and recipe inputs are
  checked before committing. Returned/drop contents are explicit results.
  Authority-side close handles disconnect/death even if client sequences are
  exhausted or the old container is no longer valid.
- World streaming accepts up to seven guest interests with radii 2–16 chunks,
  bounded by the existing shared load/generation/retirement windows. CPU
  simulation and local rendered chunk lists are independent. Guest progress
  cannot satisfy the host's rendering/loading gate. GameSession submits interests for independent guest players and retains occupied
  dimensions while the host travels.

## Discovery and replication

Linux and Windows use mjansson/mdns for discovery, Apple platforms use
Bonjour and Android uses NSD. Discovery advertises room metadata. The TCP
handshake checks [gameplay compatibility](plugins.md#lan-multiplayer-and-abi-1-extension)
before admission. The host assigns chat names, enforces message size and rate
limits, and broadcasts localized join and leave events. A disconnected
client returns to the main menu.

Each dimension retains its world, entities, environment and save ownership.
Guest movement intent is simulated with server elapsed time; client movement is
predicted and corrected. Server snapshots carry private owner storage/crafting,
public other-player views and clocks/weather. Near terrain uses bounded RLE
snapshots and revision deltas; clients derive lighting/meshes and request full
recovery on a revision gap. They do not generate/edit/save authoritative near chunks.

Inventory screens submit logical gestures, serialize one pending request at a
time and wait for acknowledgement. Window IDs, inventory/container fingerprints,
permissions, reach, destruction and dimension changes reject stale requests.
Authority handles death/disconnect cursor cleanup, personal profiles, fishing,
per-player bed occupancy/respawn/travel and per-dimension sleep percentages.
Player melee/sweep and arrows respect room PvP and identify the shooter separately
from entity IDs. Host-only administrative commands reject guest local execution.

Entity snapshots carry at most 512 live and 128 dying entities per player interest,
including item stacks and villager appearance/quotes. Replicas interpolate visual
instances and never run authoritative entity AI. Other players share model GPU
assets but retain separate animations, held-item use and fishing lines. Trade
requests bind inventory/quote revisions and recheck server reach and sight. Live
game rules and difficulty update clients after bootstrap.

Seeded distant terrain has an owned temporary cache. Selected LOD tile requests
receive host persistent edits, including cold saved chunks, with versioned
invalidations and stale-result rejection. Eight client requests, 4096 subscriptions
and two global server worker jobs bound this lane. Subscription identities reject
late results after cancel/re-add; superseded CPU replacements never cross the
GPU upload boundary. Authoritative near terrain
still never generates locally. The global roster spans registered dimensions. Feedback
events provide combat, fishing, explosions, lightning and interactive block sounds;
owner mining and held-item visuals are replicated. LAN labels cover all ten languages.

## Troubleshooting a connection

| Symptom | Check |
|---|---|
| Room absent from the list | Refresh on the local network. Try the host's numeric address and TCP port to separate discovery problems from connection problems. On Apple devices verify local network access. |
| Visible room refuses admission | Check capacity, application version, protocol, generation and gameplay plugin requirements. Restart after changing plugins. |
| Returning player has no previous inventory | Verify the same world and local data root. Guest records belong to the host world and match a local identity and credential. |
| Movement corrects or terrain reloads | The client reconciles with host state. A missing chunk revision triggers a fresh snapshot. Check the host's simulation load and network connection. |

A loopback run covers both processes on one computer. Separate devices are
needed to check network permissions, multicast discovery and mobile background
transitions on the target platforms.

## Reproducing the joined Vulkan check

Build the optional scene, then run its orchestrator on a display:

```bash
cmake --build build-local --target vulkan_lan_smoke -j2
python3 tools/lan_vulkan_smoke.py --binary build-local/vulkan_lan_smoke --assets assets
```

On Linux without a display, prefix the Python command with `xvfb-run -a` and set
`SDL_VIDEODRIVER=x11`; select the installed Vulkan driver as appropriate. Add
`--width 360 --height 640` for portrait coverage. Each run creates an isolated
temporary directory containing host/client logs, saves, movement completion and
`joined.ppm`; `--output <directory>` retains runs beneath a chosen evidence root.

## Regression coverage

The `lan_protocol_and_tcp` CTest uses real loopback sockets for framing,
connection closure, paired stream admission, room capacity, incompatibility and
large chunk-channel transfer alongside control messages. It also checks profile
round trips, corruption, credential mismatch and unsafe profile identities.

`authoritative_inventory_transactions` checks replay rejection, atomic invalid
operations, shared-container races, furnace output restrictions, crafting and
creative permission. World orchestration covers distant positive/negative guest
interests, shared loading budgets, local progress and retirement after departure.

Socket-restricted execution environments must run the real TCP test with local
socket access. A denied socket is a failed/unrun integration check, never a pass.
