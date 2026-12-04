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

Press **Play** in Unreal Editor. The editor map is empty by design: C++ assembles the field, stands, posts, player and sliotar as play starts. The geometry and procedural poses use Unreal's built-in shapes; there are no project binary assets to download.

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