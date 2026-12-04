# HurlingGame

A Windows-first Unreal Engine C++ project for a hurling practice prototype.

Run `git lfs pull` after checkout to fetch the authored pitch and stadium packages.

## Setup

Use Epic's Unreal Engine 5.7.4 and Visual Studio 2022 Build Tools 17.14 with the C++ workload (MSVC 14.44), a Windows 11 SDK (10.0.22621.0 or newer), and the .NET Framework 4.8 SDK and targeting pack. VS Code is the project source editor; it does not replace the Microsoft compiler.

With Unreal Editor closed, run from the repository root in PowerShell:

```powershell
& 'C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat' HurlingGameEditor Win64 Development "-Project=$((Resolve-Path .\HurlingGame.uproject).Path)" -WaitMutex
```

Open `HurlingGame.uproject` in Unreal Editor after building. To regenerate VS Code project files, use **Tools > Refresh Visual Studio Code Project** in the editor.

## Playtest: Ashfield first-touch drill

Press **Play** in Unreal Editor. The editor map is empty by design: C++ assembles the field, stands, posts, player and sliotar as play starts. The meshes, turf, and sounds under `Content\Ashfield` are tracked with the project. Blender is not required to play.

Ashfield defaults to DirectX 12 and Shader Model 6 on Windows, with software Lumen, virtual shadow maps, TSR, and Nanite on the instanced crowd mesh. The first launch after changing rendering settings can take longer while Unreal builds shaders.

See the [Ashfield production reference](Docs/AshfieldProduction.md) for measured adult sprint splits, UE distance targets, and the match-day asset build table.

The default drill starts with a loose sliotar near the 45 m line. The 30-second clock starts when you move. Scoop with **X**, then carry into space or pass to the runner with **A**. Press and release **B** just before the catch to strike on the first touch, or keep holding it through the catch to continue charging. **LB** at release still selects a goal attempt. With the stick neutral, a queued shot aims toward the posts; move the stick to choose a direction.

Two defenders follow repeatable routes. If you lose possession, use **L3** to switch and challenge for the sliotar again. A score, clearance, ball out, or the clock ends the rep. **View** restarts it. **Menu** cycles through the first-touch drill, the original defence drill, and solo practice.

The low sideline broadcast camera keeps right as the attacking direction. Move and aim in screen directions with the left stick; the last direction you moved is still your aim when you stop. First Touch uses a compact rep clock and score, a live radar, and contextual controller prompts. The other drills retain the shot lab. The existing keyboard bindings still work.

A light push on the left stick walks; pushing it farther builds to a run. Squeeze RT to add sprint speed progressively. Ease off before a tight turn: at full sprint it takes a moment to change direction. Keyboard movement uses the same acceleration and braking, with Shift for full sprint.

The broadcast camera keeps its side-on angle and pans toward a long strike, keeping some of the player's position in the framing. A faint trail marks the sliotar's recent flight on passes and shots. Try a charged strike from the 45 m line in solo practice and watch it cross the posts. The wind arrow shows where the breeze is blowing on screen; gusts drift airborne passes and shots, but do not move a carried or resting sliotar.

| Action | Keyboard | Xbox-style controller |
|---|---|---|
| Move and aim | WASD | Left stick |
| Sprint | Shift | RT (pressure-sensitive) |
| Solo on the run | Space | RB |
| Pass to the marked runner | J | A |
| Aim for a point | K | B |
| Aim low for a goal | Q + K | LB (L1) + B |
| Poke tackle / scoop a loose sliotar | E | X |
| Shoulder / nudge | F | Y |
| Hold to guard, jockey or shield | Q | LB |
| Switch hurlers when off the ball | Tab | L3 (left stick click) |
| Restart on attack | R | View |
| Restart on defence | C | D-pad Up |
| Cycle drills | M | Menu |

1. Draw the closest red defender toward you, then look for a gap between the other two. Aim toward the blue runner until **LINK** appears and press **A**. Control switches on the catch. The purple keeper covers the angle, lunges at low shots, and gathers loose balls. Try drawing the keeper across before using **LB + B** to shoot into the open corner.
2. Restart on defence to give the rival the sliotar. Close down and poke it loose, or hold guard in the lane when **CLEARANCE COMING** appears. A block deflects the ball; chase it down before the rival.
3. Use shoulder while closing side-on at pace to knock the ball loose or make space as the carrier. At low speed or head-on it's a nudge: it moves the opponent but doesn't win the ball by itself.
4. Toggle **Solo practice** to compare targets from the same mark. **B** aims above the bar; hold **LB** through the release of **B** to aim below it. Holding **B** longer adds power in either mode. Stick direction, wind and defenders still matter. Restarting a rep keeps its counters; toggling drills starts a fresh set.

Both ends have a net below the crossbar and a separate, taller ball-stop net behind it. The 13 m-radius hurling arc is centred on the 20 m line and curves toward midfield at each end, as specified by [GAA Official Guide, Part 2, Rule 1.4](https://learning.gaa.ie/sites/default/files/2026-04/GAA%20Rule%20Book%20April%202026.pdf). The marks do not enforce penalty positioning in this drill.

Playtest the low broadcast camera by running across midfield, cutting toward the near touchline, then taking a point shot from the 45 with **B** and a low goal shot with **LB+B**. Watch whether the camera keeps the sliotar and both uprights readable without snapping away from play.

The original defence drill still has a runner, three field defenders, and a keeper. Contact is tuned for the prototype, not an officiating model. Full teams, match rules and multiplayer are out of scope.

## Presentation assets

- The kit, helmet, hurley blade, spectators, and foley are authored by `Tools\BakeAshfield.py` in Blender. `Tools\ImportAshfield.py` imports the bake and builds its Unreal materials.
- The head geometry is adapted from [MakeHuman's bundled CC0 base mesh](https://github.com/makehumancommunity/makehuman/blob/a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/3dobjs/base.obj). The turf uses [ambientCG Grass 001](https://ambientcg.com/view?id=Grass%20001) (CC0).
- A local portrait may be sculpted and baked with `--reference` and imported by setting `ASHFIELD_PRIVATE_FACE` to its generated `T_Portrait.png`. The bake also saves an editable Blender studio in its `Private` folder. Keep the reference JSON and bake under `Saved`. The imported `Content\Ashfield\LocalLikeness` directory is ignored by Git; the shared build uses a generic face when it is absent.

To reimport, set `ASHFIELD_BAKE` to the export directory and `ASHFIELD_TURF` to the extracted Grass 001 1K JPG directory. Use a separate editor project for the import so the running game is not holding the destination assets open. Run `UnrealEditor-Cmd.exe` with that project path, `-run=pythonscript`, `-script=<absolute path to Tools\ImportAshfield.py>`, `-EnablePlugins=PythonScriptPlugin -Unattended -NullRHI -AllowCommandletAudio`, and `"-ini:Engine:[/Script/Engine.AudioSettings]:DefaultAudioCompressionType=PCM"`.

Set `ASHFIELD_REFRESH_GRAPHICS=1` to bake `M_MatchTurf` and enable Nanite on the spectator mesh from the existing assets. Start with a staging project that has the turf textures and spectator mesh but not the generated `M_MatchTurf` package. This mode does not reimport source textures or local likeness files.

The live pitch uses the native 4096 × 4096 albedo, DirectX normal, and roughness maps from ambientCG Grass 001. To reproduce them, point `ASHFIELD_TURF_4K` at the extracted 4K JPG pack in a fresh staging project and run the same import command. This path bakes only the 4K turf packages and material, leaving the crowd, audio, and local likeness untouched.