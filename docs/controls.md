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
| Pause or back | `Esc` |

Bindings are configurable under Settings > Controls. Controllers use an
Xbox-style layout by default. Native touch controls are available on Linux,
Windows, Android, and iOS and can be adjusted under Settings > Touch Controls.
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

On the first launch with settings older than version 27, the game backs up
the original settings beside the settings file with the suffix
`.pre-controls` and activates default bindings. Use the backup for reference
when recreating custom keys. There is no import or export step.

## Touch layout

Start with the left- or right-handed preset. Select a numbered button,
cycle its action and gesture, adjust size and opacity, then choose Move
and drag to the desired location. Releasing saves the position. Each swipe
starts inside its assigned area. Dragging from empty space keeps controlling
the camera even when the finger crosses a button. Pause remains available
in the upper corner.

Gameplay details: [feature reference](project-features.md),
[commands and saves](saves-and-commands.md).
