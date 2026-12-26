# Controls

| Action | Default input |
| --- | --- |
| Move / look | `WASD` / mouse |
| Jump / toggle Creative flight | `Space` / double-tap `Space` |
| Sneak, descend, or dive | `Shift` |
| Sprint | `Ctrl` |
| Attack or break / use or place | Left / right mouse button |
| Select hotbar slot | `1`-`9` or mouse wheel |
| Inventory / chat / direct command | `E` / `T` / `/` |
| Pick targeted block / swap offhand / drop | Middle mouse / `F` / `Q` (`Ctrl+Q` drops the stack) |
| Change perspective / toggle fullscreen | `F5` / `F11` |
| Complete command / previous completion | `Tab` / `Shift+Tab` |
| Browse submitted input / return toward draft | `Up` / `Down` |
| Pause or back | `Esc` |

Bindings are configurable under Settings > Controls. Controllers use an
Xbox-style layout by default. Native touch controls are available on Linux,
Windows, Android, and iOS and can be adjusted under Settings > Touch Controls.

## Chat and hotbar

Open chat with `T` or start a command with `/`. Suggestions follow the word
at the cursor. Cycle them with Tab or Shift+Tab, or tap a suggestion to
insert it. Up and Down browse submitted inputs. Returning past the newest
entry restores the draft. The session keeps up to 100 submitted inputs and
100 received messages separately.

With chat open, scroll or swipe through messages. If new lines arrive while
you are reading, select the unread prompt to jump to the latest message.
When chat is closed, recent messages remain visible for up to eight seconds.
The selected slot changes immediately, even while its underline is moving.
On short screens chat hides the hotbar to leave room for survival indicators.

## Controller defaults

| In play | Xbox-style input |
|---|---|
| Move / sprint | Left stick / press left stick |
| Jump / sneak | A / B |
| Attack / use | RT / LT |
| Previous or next slot | LB / RB |
| Open inventory | Y |
| Open command / change perspective | D-pad up / down |

Bindings are contextual. In a container, Y transfers a stack and B closes
the window. In menus the D-pad moves focus. Keyboard users can also move
between menu controls with Tab and Shift+Tab.

## Inventory and workstations

Inventory screens support Java-style left/right stack handling, Shift-click
transfer, double-click gathering, left/right drag distribution, hovered-slot
`1`-`9`/`F` swaps, and `Q`/`Ctrl+Q` dropping. Creative inventory also supports
middle-click cloning and middle-button drag filling.

In Creative and Survival, use a workstation or chest to open it. Sneak while
holding a placeable block to place it against the target. With an empty hand,
you can still open the interface while sneaking. A crafting table opens its
own 3×3 grid. In Creative, close it and press the inventory key to browse
the catalog. Inventory, workstation, storage and trade screens share a liquid
glass backdrop with a solid panel fallback.

## Changing controls

Open Settings > Controls and select keyboard and mouse or controller. Search
by action or binding. Open a row to edit its primary and alternate inputs.
The list shows the first two and a count of additional bindings. All remain
active. Use the minus button to remove one binding. Use Esc to stop recording.

For a chord, choose Chord and press the modifier before the main input.
For example, if LB + Y changes the camera, release LB alone to select the
previous slot. Completing the chord suppresses the separate LB and Y taps.
Avoid using movement or attack as a delayed prefix.

Inventory slot swaps inherit hotbar bindings. Edit the inventory row to
override it, or restore inheritance to follow the current game binding.
When two actions in the same context would respond to one input, replace
the other binding, swap the two, or go back to cancel.

## Local profiles

Select a profile per device. Under Combination, create a group to remember
the three active selections together. Groups share profiles. Select a group
and use Save as on a device before editing to give only that group a new
copy. Delete a group before deleting a profile still referenced by it.

Settings are stored in `saves/options.txt` under the [data root](saves-and-commands.md#data-locations).
When saving settings from before format 27, the game preserves the old
file as `options.txt.pre-controls` if that backup does not already exist.
Bindings start from defaults. Use the backup as a reference when recreating
custom keys. There is no profile import or export step.

## Touch layout

Start with the left- or right-handed preset. Select a numbered button,
cycle its action and gesture, adjust size and opacity, then choose Move
and drag to the desired location. Releasing saves the position. Each swipe
starts inside its assigned area. Dragging from empty space keeps controlling
the camera even when the finger crosses a button. Pause remains available
in the upper corner.

## Diagnostics

F3 opens the host simulation panel. In single-player with the panel open,
F6 pauses or resumes ticks, F7 steps a paused tick, F8 controls event tracing
and F9 exports CSV files. See [filters and export limits](block-updates.md#simulation-diagnostics).
For frame charts, CPU/GPU timings and benchmarks, open
[Settings → Performance](performance.md).

See the [feature reference](project-features.md) and [commands and saves](saves-and-commands.md).
