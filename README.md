# HurlingGame

A Windows-first Unreal Engine C++ project for a hurling practice prototype.

## Setup

Use Epic's Unreal Engine 5.7.4 and Visual Studio 2022 Build Tools 17.14 with the C++ workload (MSVC 14.44), a Windows 11 SDK (10.0.22621.0 or newer), and the .NET Framework 4.8 SDK and targeting pack. VS Code is the project source editor; it does not replace the Microsoft compiler.

With Unreal Editor closed, run from the repository root in PowerShell:

```powershell
& 'C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat' HurlingGameEditor Win64 Development "-Project=$((Resolve-Path .\HurlingGame.uproject).Path)" -WaitMutex
```

Open `HurlingGame.uproject` in Unreal Editor after building. To regenerate VS Code project files, use **Tools > Refresh Visual Studio Code Project** in the editor.

## Playtest: Ashfield defence drill

Press **Play** in Unreal Editor. The editor map is empty by design: C++ assembles the field, stands, posts, player and sliotar as play starts. The meshes, turf, and sounds under `Content\Ashfield` are tracked with the project. Blender is not required to play.

The camera is side-on and the right-hand goal is your shooting target. Move and aim in screen directions with the left stick. The last direction you moved is still your aim when you stop. The HUD shows controller prompts only; the existing keyboard bindings still work.

A light push on the left stick walks; pushing it farther builds to a run. Squeeze RT to add sprint speed progressively. Ease off before a tight turn: at full sprint it takes a moment to change direction. Keyboard movement uses the same acceleration and braking, with Shift for full sprint.

The broadcast camera keeps its side-on angle and pans toward a long strike, keeping some of the player's position in the framing. A faint trail marks the sliotar's recent flight on passes and shots. Try a charged strike from the 45 m line in solo practice and watch it cross the posts. The wind arrow shows where the breeze is blowing on screen; gusts drift airborne passes and shots, but do not move a carried or resting sliotar.

| Action | Keyboard | Xbox-style controller |
|---|---|---|
| Move and aim | WASD | Left stick |
| Sprint | Shift | RT (pressure-sensitive) |
| Solo on the run | Space | RB |
| Pass to the marked runner | J | A |
| Shoot | K (tap, or hold and release) | B (tap, or hold and release) |
| Poke tackle / scoop a loose sliotar | E | X |
| Shoulder / nudge | F | Y |
| Hold to guard, jockey or shield | Q | LB |
| Switch hurlers when off the ball | Tab | L3 (left stick click) |
| Restart on attack | R | View |
| Restart on defence | C | D-pad Up |
| Toggle defence drill / solo practice | M | Menu |

1. Draw the closest red defender toward you, then look for a gap between the other two. Aim toward the blue runner until **LINK** appears and press **A**. Control switches on the catch. The purple keeper shifts to cover the angle, lunges at low shots, and gathers loose balls in front of goal. Try drawing the keeper across before shooting into the open corner, or hold **B** to send a point over the bar.
2. Restart on defence to give the rival the sliotar. Close down and poke it loose, or hold guard in the lane when **CLEARANCE COMING** appears. A block deflects the ball; chase it down before the rival.
3. Use shoulder while closing side-on at pace to knock the ball loose or make space as the carrier. At low speed or head-on it's a nudge: it moves the opponent but doesn't win the ball by itself.
4. Toggle **Solo practice** to return to the blue pass gates and an unopposed shot from the mark. A tap produces a low shot, while a longer hold gives a faster, higher ball. The shot panel records the first bounce. Restarting a rep keeps its counters; toggling drills starts a fresh set.

Both ends have a net below the crossbar and a separate, taller ball-stop net behind it. The 13 m-radius hurling arc is centred on the 20 m line and curves toward midfield at each end, as specified by [GAA Official Guide, Part 2, Rule 1.4](https://learning.gaa.ie/sites/default/files/2026-04/GAA%20Rule%20Book%20April%202026.pdf). The marks do not enforce penalty positioning in this drill.

This is a single-player drill with a runner, three field defenders, and a keeper. Contact is tuned for the prototype, not an officiating model. Full teams, match rules and multiplayer are out of scope.

## Presentation assets

- The kit, helmet, hurley blade, spectators, and foley are authored by `Tools\BakeAshfield.py` in Blender. `Tools\ImportAshfield.py` imports the bake and builds its Unreal materials.
- The head geometry is adapted from [MakeHuman's bundled CC0 base mesh](https://github.com/makehumancommunity/makehuman/blob/a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/3dobjs/base.obj). The turf uses [ambientCG Grass 001](https://ambientcg.com/view?id=Grass%20001) (CC0).
- A local portrait may be sculpted and baked with `--reference` and imported by setting `ASHFIELD_PRIVATE_FACE` to its generated `T_Portrait.png`. The bake also saves an editable Blender studio in its `Private` folder. Keep the reference JSON and bake under `Saved`. The imported `Content\Ashfield\LocalLikeness` directory is ignored by Git; the shared build uses a generic face when it is absent.

To reimport, set `ASHFIELD_BAKE` to the export directory and `ASHFIELD_TURF` to the extracted Grass 001 1K JPG directory. Use a separate editor project for the import so the running game is not holding the destination assets open. Run `UnrealEditor-Cmd.exe` with that project path, `-run=pythonscript`, `-script=<absolute path to Tools\ImportAshfield.py>`, `-EnablePlugins=PythonScriptPlugin -Unattended -NullRHI -AllowCommandletAudio`, and `"-ini:Engine:[/Script/Engine.AudioSettings]:DefaultAudioCompressionType=PCM"`.