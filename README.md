# Cube World Alpha Skill Tree Mod

Eight active spells provide two class paths for each of the four original classes. Choose a path at level 5, unlock its upgrade at level 10, and reset the choice near a town merchant. Each character keeps its own saved choice.

The mod targets the 32-bit Cube.exe Alpha 0.1.1 release. Prepare an isolated test copy from a compatible game installation. The setup script verifies the executable SHA-256, and the loader checks its version and patch instructions at startup.

## Run the test copy

Prepare the test copy once, then launch it from this repository. Rebuilt DLLs and the skill icon atlas are installed before the next launch.

```bash
./build.sh
./prepare-test.sh "/path/to/Cube World Alpha"
./launch-test.sh
```

Choose one of the prepared characters and the **Training** world. **N5** profiles can choose a mod path. **N10** profiles also qualify for its upgrade. The Warrior has a sword, shield, and defensive specialization.

| Key | Action |
| --- | --- |
| X | Open or close the spellbook. **Base Skills** keeps the game's original point and specialization controls. **Class Paths** shows the mod spells. |
| F9 / F10 | Choose a branch at level 5 or above. |
| Mouse click | Select a path or equip an eligible mod spell in slot 4. |
| Hover / Scroll | Hover over a spell to read its effect, cooldown, and level requirements. Scroll to browse longer paths. |
| F11 | Reset the choice near a town merchant while the tree is open. |
| 4 | Cast the equipped mod spell in solo play. Its icon appears in slot 4. Cube World handles the key when there is no equipped mod spell. |
| Ctrl+4 | Show and use the original slot 4 while a mod spell is equipped. |

Both paths show their spells and unlock levels. Hover over each spell for its effect and level upgrade. The Banner marks its protection radius on the ground, roots climb around trapped enemies, and the Prism forms a crystal around its target. Aiming helps with Shadow Step, Piercing Shot, and Chain Lightning. The Prism can target a nearby pet.

To extend a path, add a record to the catalog in `spells.h` with a unique, stable ID, class, path, level requirements, atlas cell, descriptions, cooldown, and cast function. The spellbook lists the catalog in order within each path. The first entry in each path is the default for older character saves. The equipped spell and path are saved together.

## Build and install under Wine

The build requires `clang`, `lld-link`, 32-bit Wine headers and import libraries, Python 3, and `flock`. Set `WINE_INCLUDE_DIR` and `WINE_PE32_LIB_DIR` if Wine is installed elsewhere.

`build.sh` produces `build/ArbreAlpha.dll`. `prepare-test.sh` verifies the original executable, adds eight ready-to-test characters to the isolated test saves, copies `assets/skill-icons-pixel.bmp`, and installs the DLL as `dinput8.dll`. The test copy uses its own saves and Wine prefix. At load time, the DLL forwards DirectInput calls to Wine's system library.

For manual installation, place the DLL as `dinput8.dll` beside a **copy** of `Cube.exe`, copy `skill-icons-pixel.bmp` into an `assets` folder beside it, and launch with `WINEDLLOVERRIDES='dinput8=n,b;mscoree,mshtml='`. Character paths are stored in `Save/ArbreAlpha-*.txt` beside the game executable.

## Test the spells

The native combat harness checks the eight spells and their level-10 upgrades against simulated entities and engine calls.

```bash
cc -std=c17 -O2 -Wall -Wextra -Werror verification-combat.c -lm -o /tmp/cw-alpha-verification
/tmp/cw-alpha-verification
```

Press X and use **Base Skills** to check a native tooltip and spend a native skill point. Switch to **Class Paths**, hover over a mod spell to read its tooltip, then click to equip it. Switch back to **Base Skills** and check the same native skill rank. Close the menu with X. Verify that slot 4 shows the equipped icon, 4 casts the spell, holding 4 does not requeue it, and Ctrl+4 shows and uses the original slot. Check that typing 4 in chat produces no cast.

For an in-game check, select **Warrior N5**, enter solo play, press X, and choose Riposte in the spellbook. Close X, block an attack, then press 4 within two seconds. Riposte should push the attacker back and deal an impact. Load the same character again to check that the choice persists. Near a town merchant, press F11 while the tree is open to reset the choice, then select Banner.

Check that Shadow Step moves behind its target when the path is clear, Blind Powder interrupts nearby enemies, Piercing Shot hits enemies along a line, Root Trap immobilizes its first trigger, Chain Lightning bounces between targets, and Prism absorbs incoming damage.

Each launch writes a log under `test-copy/logs` with loader status, menu activity, saved paths, and spell casts.

## Technical references

[Cube Alpha executable address map](https://github.com/qad3n/cube-alpha-decomp) · [Qube loader SDK for this SHA-256](https://github.com/Exile720/CubeWorld-Mods/tree/main/external/Qube-Loader) · [Cube World character and world save formats](https://github.com/voximity/cw-decomp/blob/main/crates/cw-client/src/persist.rs)
