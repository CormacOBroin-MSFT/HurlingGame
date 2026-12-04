# HurlingGame

A Windows-first Unreal Engine C++ project for a hurling practice prototype.

## Setup

Use Epic's Unreal Engine 5.7.4 and Visual Studio 2022 Build Tools 17.14 with the C++ workload (MSVC 14.44), a Windows 11 SDK (10.0.22621.0 or newer), and the .NET Framework 4.8 SDK and targeting pack. VS Code is the project source editor; it does not replace the Microsoft compiler.

With Unreal Editor closed, run from the repository root in PowerShell:

```powershell
& 'C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat' HurlingGameEditor Win64 Development "-Project=$((Resolve-Path .\HurlingGame.uproject).Path)" -WaitMutex
```

Open `HurlingGame.uproject` in Unreal Editor after building. To regenerate VS Code project files, use **Tools > Refresh Visual Studio Code Project** in the editor.

## Playtest: Ashfield Pass & Finish

Press **Play** in Unreal Editor. The editor map is empty by design: C++ assembles the field, stands, posts, player and sliotar as play starts. The meshes, turf, and sounds under `Content\Ashfield` are tracked with the project. Blender is not required to play.

The camera is side-on and the right-hand goal is your shooting target. Move and aim in screen directions, using either the left stick or WASD. The last direction you moved is still your aim when you stop.

A light push on the left stick walks; pushing it farther builds to a run. Squeeze RT to add sprint speed progressively. Ease off before a tight turn: at full sprint it takes a moment to change direction. Keyboard movement uses the same acceleration and braking, with Shift for full sprint.

| Action | Keyboard | Xbox-style controller |
|---|---|---|
| Move and aim | WASD | Left stick |
| Sprint | Shift | RT (pressure-sensitive) |
| Solo on the run | Space | RB |
| Pass | J | A |
| Shoot | K (tap, or hold and release) | B (tap, or hold and release) |
| Scoop from slightly farther away | E | X |
| Reset to the mark | R | View |

1. Aim up or down toward a blue gate and pass. The highlighted gate is the one the pass will be assisted toward. A first bounce inside the ring counts; a pass into space is unassisted. Run onto the loose sliotar to collect it, or reset.
2. From the mark, tap shoot for a low strike. Reset and hold then release to send a faster, higher ball. Between the posts, below the bar is a goal and above is a point. The shot panel records the first-bounce distance; resets preserve your session's results.
3. Walk slowly with a shallow stick tilt, then sprint, solo, and cut across the pitch. Check whether slow adjustments are precise and sprint cuts have weight without feeling delayed. You keep possession through the solo and can pass or shoot without waiting for a timing window.

This is the single-player practice slice, not a match. Teams, AI, official rules and multiplayer are outside this milestone.

## Presentation assets

- The kit, helmet, hurley blade, spectators, and foley are authored by `Tools\BakeAshfield.py` in Blender. `Tools\ImportAshfield.py` imports the bake and builds its Unreal materials.
- The head geometry is adapted from [MakeHuman's bundled CC0 base mesh](https://github.com/makehumancommunity/makehuman/blob/a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/3dobjs/base.obj). The turf uses [ambientCG Grass 001](https://ambientcg.com/view?id=Grass%20001) (CC0).
- A local portrait may be sculpted and baked with `--reference` and imported by setting `ASHFIELD_PRIVATE_FACE` to its generated `T_Portrait.png`. The bake also saves an editable Blender studio in its `Private` folder. Keep the reference JSON and bake under `Saved`. The imported `Content\Ashfield\LocalLikeness` directory is ignored by Git; the shared build uses a generic face when it is absent.

To reimport, set `ASHFIELD_BAKE` to the export directory and `ASHFIELD_TURF` to the extracted Grass 001 1K JPG directory. Use a separate editor project for the import so the running game is not holding the destination assets open. Run `UnrealEditor-Cmd.exe` with that project path, `-run=pythonscript`, `-script=<absolute path to Tools\ImportAshfield.py>`, `-EnablePlugins=PythonScriptPlugin -Unattended -NullRHI -AllowCommandletAudio`, and `"-ini:Engine:[/Script/Engine.AudioSettings]:DefaultAudioCompressionType=PCM"`.