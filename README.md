# HurlingGame

A Windows-first Unreal Engine C++ project for a hurling practice prototype.

## Setup

Use Epic's Unreal Engine 5.7.4 and Visual Studio 2022 Build Tools 17.14 with the C++ workload (MSVC 14.44), a Windows 11 SDK (10.0.22621.0 or newer), and the .NET Framework 4.8 SDK and targeting pack. VS Code is the project source editor; it does not replace the Microsoft compiler.

With Unreal Editor closed, run from the repository root in PowerShell:

```powershell
& 'C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat' HurlingGameEditor Win64 Development "-Project=$((Resolve-Path .\HurlingGame.uproject).Path)" -WaitMutex
```

Open `HurlingGame.uproject` in Unreal Editor after building. To regenerate VS Code project files, use **Tools > Refresh Visual Studio Code Project** in the editor.

## Playtest: Ashfield

Press **Play** in Unreal Editor. The editor map is empty by design: C++ assembles the field, stands, posts, player and sliotar as play starts. The geometry and procedural poses use Unreal's built-in shapes; there are no project binary assets to download.

| Input | Action |
|---|---|
| **WASD**, **Shift** | Run, or hold Shift to sprint |
| **Mouse** | Turn and aim; look up or down for a higher or lower strike |
| **Space** | Pop the sliotar with the hurley. Keep pace with it to recover the solo |
| **Left click** | Strike directly, or click while the solo meter is green for more pace |
| **E**, **R** | Scoop a loose sliotar nearby, or reset player and ball to the mark |

1. Shoot from the mark, then reset and try a timed solo strike. Look for the pop, swing and follow-through. The shot panel reports launch speed and first-bounce distance; a first-flight shot between the posts counts as a goal below the bar or a point above.
2. Try a solo while running, then try changing direction to drop it. Follow the gold marker and scoop the loose ball, or press **R** to repeat. Reset preserves shot count and best distance until you leave play.
3. Give feedback on camera comfort, whether the timing window feels fair, how clearly the hurley contacts the ball, and whether the two strike speeds and bounces feel distinct.

This is the single-player practice slice, not a match. Teams, AI, official rules and multiplayer are outside this milestone.