# HurlingGame

A Windows-first Unreal Engine C++ hurling game with a local 15-a-side exhibition mode and controller training drills.

Run `git lfs pull` after checkout to fetch the authored pitch, venue, crowd and hurler art.

To build a Windows playtest that runs without the editor:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Package-Ashfield.ps1
```

Open `Saved\WindowsPlaytest\HurlingGame.exe` for playtesting. It is the refreshed standalone build; older editor staging folders are not updated by packaging.

## Setup

Use Epic's Unreal Engine 5.8.4 and Visual Studio 2022 Build Tools 17.14 with the C++ workload (MSVC 14.44), a Windows 11 SDK (10.0.22621.0 or newer), and the .NET Framework 4.8 SDK and targeting pack. VS Code is the project source editor; it does not replace the Microsoft compiler.

With Unreal Editor closed, run from the repository root in PowerShell:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat' HurlingGameEditor Win64 Development "-Project=$((Resolve-Path .\HurlingGame.uproject).Path)" -WaitMutex
```

Open `HurlingGame.uproject` in Unreal Editor after building. To regenerate VS Code project files, use **Tools > Refresh Visual Studio Code Project** in the editor.

## Playtest: 15-a-side at Ashfield Park

Press **Play** in Unreal Editor to open **Match Setup**. Use **D-pad up/down** to highlight an option, **left/right** to change clubs, half length or difficulty (**Amateur**, **Club** [default], **Inter-county**, **All-Star**), and **A** to start. You control one hurler at a time; the other 29 use AI tuned via `Content/Ashfield/Data/DA_HurlAITuning.uasset` (`UHurlAITuning`). Both sides start with a keeper, three full backs, three half backs, two midfielders, three half forwards and three full forwards.

**Menu** pauses a match; **A** resumes, **B** returns to team setup, **View** restarts, **Y** cycles the through-ball assist (**Assisted** [default], **Semi**, **Manual**; also `hurl.Pass.Assist`), and **X** turns the tackle icon on or off (default on; also `hurl.Tackle.Icon on|off`). At full-time, **A** plays a rematch. From team setup, **Menu** opens First Touch, Contact and Solo in succession, then returns to setup.

- Off the ball, tap **LB** to switch to the nearest available hurler to the sliotar (or to its expected landing area on a puck-out). To choose someone else, click **R3**, aim with the right stick, and tap **LB** to take over the highlighted hurler. You can release the right stick before switching. A teammate who catches your pass or gathers the ball still takes over automatically.
- Aim the left stick at a teammate and press **A**: nearby teammates get a one-handed hand pass; longer passes use a two-handed hurley strike. **Hold RB** to run with the sliotar balanced on the bas; **release RB** to take it back into the hand while you have a hand return left. Off the ball, **X** tackles, scoops or leaps for a high ball, **B** is the shoulder, **hold LT** to jockey and **hold LB** to guard.
- With the sliotar, **Y** plays a **through ball** into a teammate's run. On **Assisted** it locks onto the best runner in the stick direction and leads him by his speed times the ball's flight time (on the sliotar's own drag and the wind), so he meets it in stride; a standing teammate starts a run when you let go of **Y**, and a runner carries on with his. **Semi** keeps that aim but the power comes from how long you hold **Y** (about 11 m for a quick tap, 41 m for a full 0.8 s hold); **Manual** plays it along the stick with the hold power and no target lock. **LB + A** is the **lob**: it goes up at 40–55° (steeper the shorter it is) and drops over defenders onto your teammate, ahead of him if he is running, or into space if nobody is in the stick direction. It stays in the air about twice as long as an **A** pass over the same distance (2.4 s against 1.25 s at 25 m), so defenders can get to the drop. Using **LB** for the lob never switches hurlers. In a match every pass carries the Phase 2 aim and power error; through balls carry 1.6 times the error of an **A** pass and lobs 1.15 times. These tunables live in `Content/Ashfield/Data/DA_HurlPassingTuning.uasset` (`UHurlPassingTuning`). Off the ball, press **Y** while a pass is on its way to a teammate to play a first-time through ball as he catches it (like **B** for a first-time shot); otherwise **Y** does nothing without the sliotar.
- **B** aims above the crossbar for a point. Hold **LB** through the release of **B** to strike for goal. You can shoot as you ease off **RT**, without stopping. Pressing **B** during a solo pops the sliotar up off the bas and strikes it off the hurley without a catch: contact comes about 0.42 s after the input, with 20–30% more aim error than a strike from the hand (less for skilled hurlers). Hold **B** to charge while the sliotar stays on the bas. **A** during a solo also strikes the pass off the hurley, unless a nearby teammate can take a hand pass and you still have a hand return left. Each goal is worth three points. Follow the match score, half, clock and attacking direction on the broadcast HUD.
- Holding **B** fills the power meter in about 0.7 s, quickly at first and slower near the top. The last 10% is the red overcharge zone: the strike goes furthest, but its aim error grows. A full, clean, planted strike carries about 97 m. While you charge, push the **right stick** up to loft a point higher or down to drive it flatter; on a goal attempt it picks the top or bottom corner. In a match every shot carries aim error that grows with distance, pressure, running speed, a weak-side swing and fatigue. The AI uses the same model, and reads the wind. Keepers react 0.20–0.35 s after the strike, depending on difficulty, then lunge and dive as far as their body and hurley reach. Shot speed and placement decide the save: a hard shot into a low corner from 13 m usually beats the keeper, and one straight at him rarely does. Striking and keeper tunables live in `Content/Ashfield/Data/DA_HurlStrikeTuning.uasset` (`UHurlStrikeTuning`).
- **Tackling follows the ball, as in the real game.** Off the ball, **X** is the stick tackle: it picks the tackle from where the sliotar is and where you stand. Against a solo (sliotar on the bas) it is a **flick**, best from in front or beside. Against a strike, from the moment he tosses the sliotar until he hits it, it is a **hook** from behind or beside, or a **block** from in front; the toss now lasts 0.26-0.34 s (shorter with a marker close, longer in space), so hooks and blocks are about timing: they must land before he hits it, and a swing that arrives after the strike is simply too late. With the sliotar **in his hand** the stick can never win it: a swipe is a whiff, or a free for **Striking the hand** if it catches him. Shoulder him instead, or press until he has to solo, strike or pass. **B** off the ball is the **shoulder**: side-on at a run it can knock the ball loose or knock him off balance; from behind (**Charge from behind**), front-on (**Frontal charge**) or with the ball nowhere near (**Not playing the ball**) it is a free, a penalty inside your own large rectangle. A late or reckless flick or hook can be whistled for **Pulling**. A good tackle lands within about 0.12 s of the right moment; the angle, how fast the carrier is pulling away and the two players' strength and balance also count. **Hold LT** to jockey: you shuffle at up to 4.5 m/s, facing the ball carrier in the DefendHook stance, and a tackle from a settled jockey is a little more likely to win the ball (**hold LB** is still the guard that blocks passing lanes). On a loose ball **X** scoops it, or flicks it on along the ground when a rival is closer to it. The icon above the rival shows what **X** will do (**X FLICK**, **X HOOK**, **X BLOCK**) or **NO TACKLE** when the ball is in his hand. Whistled tackles replay in slow motion (`hurl.Replay.TackleSlowMo on|off`). The AI tackles by the same rules: it presses a carrier with the ball in the hand and shoulders only side-on, times flicks on the solo and hooks or blocks the toss. Tackling tunables live in `Content/Ashfield/Data/DA_HurlTackleTuning.uasset` (`UHurlTackleTuning`).
- **D-pad left/right** cycles **Pro Angled** (default), **Broadcast**, and **End-to-End** in live play or from the Pause menu; **D-pad up/down** adjusts camera zoom depth (**Very Close** through **Very Wide**, also via `hurl.Camera.Zoom`). Camera angle and zoom depth stay active when switching hurlers. All camera and replay tunables live in `Content/Ashfield/Data/DA_HurlCameraTuning.uasset` (`UHurlCameraTuning`).
- Play starts with a throw-in, resumes with puck-outs after scores, and uses sideline cuts and 65s. Teams swap ends at halftime. `?QuickMatch` skips setup; `?HalfSeconds=120` starts a custom-length match directly. Substitutions and multiplayer are outside the local match.
- During a restart, aim without leaving the mark. **A** pucks the ball into play, **B** goes for a point, and **LB+B** drives low. On a penalty, **B** drives low on its own. If you leave a restart unattended, the taker plays it automatically. The camera follows a puck-out from the hand until the ball is recovered or play restarts. Sideline cuts, frees, 65s, and penalties use a planted ground strike.
- The match carry meter allows about seven running steps in hand: **13.8 m or 2.6 seconds**, whichever comes first. This is more forgiving than the standard GAA four-step rule. Soloing on the hurley does not use the meter, and taking it back into the hand gives you a fresh allowance. Hand returns follow the GAA rule: after catching the sliotar you may take it back into the hand from the hurley once; after lifting it off the ground, twice. The count starts again each time the sliotar leaves you, for example after a strike, a hand pass or a spill. The HUD pips beside the carry meter show the returns you have left, and the controller rumbles when you use the last one. With none left, releasing **RB** keeps the sliotar on the bas, and **B** or **A** plays it off the hurley. The AI follows the same rule. The limits live in `UHurlHandlingTuning` (`DA_HurlHandlingTuning`), where a ruleset can change the number of hand takes or disable hand passing. A strong charge from the front or back gives away a free, or a penalty if committed by a defender in their own large rectangle. Keep shoulder challenges side-on.

## AI-vs-AI playtest baseline

See the [Phase 0 systems report](Docs/PlaytestSystemsReport.md) for the pre-change gameplay and camera settings. Build the editor target above first, then run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Run-PlaytestSim.ps1 -Workers 3 -CheckDeterminism
```

The runner launches TestPitch in QuickMatch with `-NullRHI`, a fixed 60 Hz step, deterministic Chaos, and synchronous animation/component ticks. Fixed delta alone did not produce repeatable pass stats: carried balls and releases use evaluated sockets. It runs `hurl.Sim.Run <matches> <minutes> <seed>` (default: 20 matches, 10 live-clock minutes each, seeds 120600–120619). Both sides use the active difficulty preset (default **Club**, overridable via `?Difficulty=Amateur|Club|InterCounty|AllStar`). Each match runs in a fresh hidden below-normal-priority process, reseeds the gameplay random stream, and sets a small centre throw-in offset; wind restarts at each match's elapsed time. Use `-Workers N` to run up to `N` matches concurrently and merge their stats and camera frames in exact match order with zero cross-match state carryover; each worker consumes ~3.5–4 GiB of RAM, so choose a count that fits the machine. `-CheckDeterminism` repeats match 1 at the starting seed in a fresh process and verifies exact equality (both stats and camera SHA-256 on `-Matches 1`, or exact row-1 equality on multi-match runs). For a short smoke run use `-Matches 2 -Minutes 0.5 -Name sim_smoke`. Rendered standalone QuickMatch can use the same command with a fixed step. Fixed-step runs can use world time dilation; compare only runs with matching timestep, dilation, build, content and tick settings.

`Saved\Sim\<name>.csv` measures targeted passes, not clearances. Pass length/lateral change is from release to first catch, block, ground hit or stoppage; a completion requires a teammate's catch before ground. Receive-to-release is sampled for open-play possessions released as a pass, clearance or strike, not for lost possession or set-piece setup. Shot bands use planar distance to centre posts at release; scores and saves apply to that flight before it ends. Tackle wins mean a spill from a discrete poke or shoulder attempt; separate jostle spills are not counted as won attempts. Handling fouls include overcarry and third catch. The `_camera.csv` is the final manager POV every update, including cut and dead-ball flags and normalized screen coordinates for the sliotar and spectated hurler (−1 if behind the lens). The spectator follows the home-side camera selection without possessing any hurler.

## Practice drills

The default map is the editable Unreal level `/Game/Ashfield/Maps/AshfieldPark`, which hosts the daylight sun, overcast skylight, volumetric clouds, fog, and post-process volume while C++ spawns the two-tier stadium, perimeter trees, pitch, posts, crowd, hurlers, and sliotar at play start. The meshes, turf, audio, and UI assets under `Content\Ashfield` are tracked with the project. Blender is not required to play.

Ashfield defaults to DirectX 12 and Shader Model 6 on Windows, with software Lumen, Virtual Shadow Maps, TSR, and Nanite on the crowd and opaque stadium meshes. The first launch after changing rendering settings can take longer while Unreal builds shaders.

See the [Ashfield production reference](Docs/AshfieldProduction.md) for measured adult sprint splits, UE distance targets, and the match-day asset build table.

The First Touch drill starts with a loose sliotar near the 45 m line. The 30-second clock starts when you move. Scoop with **X**, then carry into space or pass to the runner with **A**. Press and release **B** just before the catch to strike on the first touch, or keep holding it through the catch to continue charging. **LB** at release still selects a goal attempt. With the stick neutral, a queued shot aims toward the posts; move the stick to choose a direction.

Two defenders follow repeatable routes. If you lose possession, tap **LB** to switch and challenge for the sliotar again. A score, clearance, ball out, or the clock ends the rep. **View** restarts it.

Move and aim with the left stick; the last direction you moved is still your aim when you stop. In the drills, attack to the right in the sideline views or push up in Upfield. First Touch uses a compact rep clock and score, a live radar, and contextual controller prompts. The other drills retain the shot lab. The existing keyboard bindings still work.

A light push on the left stick walks; pushing it farther builds to a run. Squeeze RT to add sprint speed progressively. Ease off before a tight turn: at full sprint it takes a moment to change direction. Keyboard movement uses the same acceleration and braking, with Shift for full sprint.

Pro Angled (default) keeps the diagonal northwest match angle with active player + sliotar framing and landing-zone lead. Broadcast returns the side-on stand gantry (12–18 m high, 35–50 m off the touchline, 30–40° nominal FOV). End-to-End sits behind the attacking direction and leads to the predicted landing zone on long strikes; stick up always attacks upfield, including after halftime. All three modes share the unified critically damped spring rig (`UHurlCameraTuning`), keep the ball and active player framed (prioritising the ball with an off-screen player edge arrow at clamp limits), and keep the gold sliotar marker and trail readable against stands or sky. Gusts drift airborne passes and shots, but do not move a carried or resting sliotar.

| Action | Keyboard | Xbox-style controller |
|---|---|---|
| Move and aim | WASD | Left stick |
| Sprint | Shift | RT (pressure-sensitive) |
| Balance the sliotar on the run | Hold Space; release to catch | Hold RB; release to catch |
| Pass to the marked runner | J | A |
| Through ball (with the sliotar; hold for power on Semi and Manual; off the ball, a first-time through ball on an incoming pass) | F | Y |
| Lob / high pass | Q + J | LB (L1) + A |
| Aim for a point | K | B |
| Aim low for a goal | Q + K | LB (L1) + B |
| Stick tackle (flick / hook / block), scoop a loose sliotar, jump catch | E | X |
| Shoulder / nudge (off the ball) | K | B |
| Hold to guard or shield | Q | LB |
| Hold to jockey (DefendHook stance, off the ball) | Left Ctrl | LT |
| Switch hurlers when off the ball | Tab | Tap LB (L3 also works) |
| Choose a switch target in a match | — | R3, aim right stick, tap LB |
| Restart on attack | R | View |
| Restart on defence | C | D-pad Up |
| Cycle drills | M | Menu |
| Change camera angle | V (next) | D-pad left/right |

1. Draw the closest red defender toward you, then look for a gap between the other two. Aim toward the blue runner until **LINK** appears and press **A**. Control switches on the catch. The purple keeper covers the angle, reacts a moment after the strike, lunges at low shots, and gathers loose balls. Try drawing the keeper across before using **LB + B** to shoot into the open corner; a hard, low shot there beats him most often.
2. Restart on defence to give the rival the sliotar. Close down: while it is in his hand the icon shows **NO TACKLE**, so press him or shoulder him side-on, then flick it off his bas when he solos or hook his strike. Hold guard (**LB**) in the lane when **CLEARANCE COMING** appears. A block deflects the ball; chase it down before the rival.
3. Use the shoulder (**B** off the ball) while closing side-on at pace to knock the ball loose or knock him off balance. At low speed it's a nudge: it moves the opponent but doesn't win the ball by itself. With the sliotar, **B** is the shot instead.
4. Toggle **Solo practice** to compare targets from the same mark. **B** aims above the bar; hold **LB** through the release of **B** to aim below it. Holding **B** longer adds power in either mode. Stick direction, wind and defenders still matter. Restarting a rep keeps its counters; toggling drills starts a fresh set.

Both ends have a net below the crossbar and a separate, taller ball-stop net behind it. The 13 m-radius hurling arc is centred on the 20 m line and curves toward midfield at each end, as specified by [GAA Official Guide, Part 2, Rule 1.4](https://learning.gaa.ie/sites/default/files/2026-04/GAA%20Rule%20Book%20April%202026.pdf). The marks do not enforce penalty positioning in this drill.

Playtest by cycling the camera with the **D-pad** at midfield (or in the Pause menu), then try **Pro Angled** or **End-to-End** and hold **B** for a point from the 45. Watch the sliotar through its arc and between the uprights. Try a low **LB+B** shot too and check that switching angles does not change your aim.

The original defence drill still has a runner, three field defenders, and a keeper. Contact is tuned for the prototype, not an officiating model.

## Presentation assets

- [Playtest Fixes Plan](Docs/PlaytestFixesPlan.md): active Phases 0–7 roadmap (Phases 0–5 complete, Phases 6–7 next, updated Phase 3/6 rules & build notes).
- [AAA Locomotion & Feel Implementation Plan](Docs/AAA_Locomotion_Implementation_Plan.md): Phases 0–8 Pose Search, MetaHuman, movement, carry, and presentation spec (landed).
- [Match delivery plan](Docs/AshfieldMatchDelivery.md): release scope, match laws, AI and the Windows handoff.
- [Runtime animation and asset rebuild](Docs/AshfieldRuntimeAnimation.md): the hero kit, pose clips, crowd atlas, stadium imports and staged Unreal captures.
- [Source ledgers](Docs/Sources): the pinned materials and meshes used by the shared build. The current hurler uses a generic head; any optional local portrait assets under `Content\Ashfield\LocalLikeness` remain ignored by Git.
- `Tools\BakeAshfield.py` and `Tools\ImportAshfield.py` still provide the original procedural stand-ins and foley. The live pitch uses the authored Grass008 material and the original goal-end geometry built by `Tools\BuildPitch.py`.