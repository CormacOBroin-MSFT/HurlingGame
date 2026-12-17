# Hurling Game: Playtest Fixes Plan (Dec 2026)

**Audience:** coding agent (GitHub Copilot) working in the `HurlingGame` repo.
**Relationship to [`AAA_Locomotion_Implementation_Plan.md`](AAA_Locomotion_Implementation_Plan.md):**
- That plan's **Phase 0** (repo safety, Git LFS, input tapes, metrics harness) is a **prerequisite** for this plan — and AAA Phases 0–8 are already landed on the base branch (`a7ca324`).
- Item 7 (animations) of the playtest feedback **is** that plan. It isn't repeated here.
- Camera work here **replaces** AAA plan items 8.0.2, 8.0.3, 8.1 and 8.4. Where they conflict, this file wins.

**Design pillar from the playtest:** *the best feeling is pinging the ball long distances.* When a trade-off is unclear, favour clean, powerful, long striking and readable play.

---

## Current progress ledger (as of `main`)

| Phase | Status | Branch / PR | Key deliverables & verified results |
|---|---|---|---|
| **AAA P0–P8** | **DONE** | `cormacobroin-msft-hurling-vertical-slice` (`a7ca324`) | Git LFS, UE 5.8.4, GASP Dense locomotion, MetaHuman UE5 rig, native Pose Search `ABP_Hurler_MM`, `DA_HurlMovementTuning`, 6-state `EHurleyCarry`, `DA_HurlArchetypeAnimProfile`, 4K Megascans turf, MegaLights, layered audio, 5-layer camera |
| **PT P0** | **DONE** | `cormacobroin-msft-pt-p0-report-sim` (`9101e24`, PR #1) | `Docs/PlaytestSystemsReport.md`, deterministic headless `hurl.Sim.Run` + `Tools/Run-PlaytestSim.ps1` (`-Workers`), `Docs/Baselines/baseline_sim_senior_20x10.csv` |
| **PT P1** | **DONE** | `cormacobroin-msft-pt-p1-camera` (`27c0ccd`, PR #2) | `UHurlCameraTuning` (`DA_HurlCameraTuning.uasset`), zero-judder critically damped springs (`TG_PostUpdateWork`), unified framing solver, Pro Angled / Broadcast / End-to-End modes + 5-step D-pad Zoom Depth, 60 Hz interpolated replays, `HurlingGame.PT.Camera.*` |
| **PT P2** | **DONE** | `cormacobroin-msft-pt-p2-ai-passing` (`55bc206`, PR #4) | `UHurlAITuning` (`DA_HurlAITuning.uasset`), control/decision phases + ≤25% first-time strikes, 140° vision cone + 1.5 s scan memory + head-turn hook, pass cost terms & >35 m switch gate, deterministic Gaussian errors & mishits (both teams + human assist bounds), AI sprinting with stamina, 4-tier difficulty (`Amateur / Club [default] / Inter-county / All-Star`), `HurlingGame.PT.AI.*`, `Docs/Baselines/pt_p2_ai_club_3x10.csv` (`1.367 s` median hold, `69.48%` Club completion, `0.19%` >40 m, `0.00` switches) |
| **PT P3** | **DONE** | `cormacobroin-msft-pt-p3-handling-solo-strike` (PR pending, stacked on PR #4) | `UHurlHandlingTuning` (`DA_HurlHandlingTuning.uasset`), `EHurlPossessionStart` + `FCarry` hand-return ledger (caught + 1 / lifted + 2, `MaxHandTakes` / `bLiftCountsAsHandTake` / `bAllowHandPass` ruleset toggles), pop-up strike off the hurley (`0.42 s` input→contact, `σ ×1.2–1.3` skill-scaled), catch input inert with no returns, AI locked-solo strike/pass off the hurley (`≤ 3 s`), HUD return pips + last-return rumble/cue, `HurlingGame.PT.Handling.*` |
| **PT P4** | **DONE** | `cormacobroin-msft-pt-p4-striking-keeper` (PR pending, stacked on P3) | `UHurlStrikeTuning` (`DA_HurlStrikeTuning.uasset`): 0.70 s ease-out power meter (100 % after 0.69 s) with a 90–100 % overcharge zone (sigma ×1.0→×1.5); planted max 35.6→36.0 m/s and a 33→36° long loft (Chaos carry 93.3→97.3–98.3 m); right-stick loft (+8°/−10°, goal top/bottom corner); distance/pressure/speed/weak-side/fatigue shot error on every match strike (AI and bounded human assist, solo ×1.2–1.3 stacked); AI wind read, power solver and keeper-aware goal placement; keeper reaction 0.20–0.35 s by skill, body-dimension reach/dive, speed/placement save chance; `HurlingGame.PT.Strike.*` |
| **PT P5** | **DONE** | `cormacobroin-msft-pt-p5-passing-options` (PR pending, stacked on P4) | `UHurlPassingTuning` (`DA_HurlPassingTuning.uasset`): `Y` with the sliotar = through ball (hold = power), off the ball still the shoulder; `LB + A` = lob at 40–55° (`LB` used for a lob never switches); Assisted / Semi / Manual assist (pause menu `Y`, `hurl.Pass.Assist`, default Assisted); lead = receiver run × flight time on the sliotar's drag, damping and wind; the receiver starts or keeps his run on release and times it to the struck ball; through-ball sigma ×1.6 and lob ×1.15 on the Phase 2.3 model (fixed 9 draws, solo scale stacks); defenders read a lob's drop; **45/45 (100 %)** live Assisted through balls received in stride (model: 96.8 % of 2,000); `HurlingGame.PT.Pass.*` |
| **PT P6** | **DONE** | `cormacobroin-msft-pt-p6-tackling` (PR pending, stacked on P5) | `UHurlTackleTuning` (`DA_HurlTackleTuning.uasset`): explicit ball state (`InHand / OnHurley / StrikeToss / Airborne / Loose`) checked as every human and AI tackle lands; off the ball `X` = contextual flick / hook / block (scoop, leap or ground flick on a free ball), `B` = shoulder, hold `LT` = jockey (`DefendHook`), `Y` = first-time through ball only; the stick never wins a ball in the hand (whiff, or "Striking the hand"); strike toss 0.26–0.34 s by pressure (was 0.12–0.17 s), Phase 3 pop-up unchanged; success from a ±0.12 s window, approach angle, escape speed and tackling vs `BalanceScale`; shoulder legal only side-on (50–130°) and playing the ball, else "Charge from behind" / "Frontal charge" / "Not playing the ball"; context / no-tackle icon (pause menu `X`, `hurl.Tackle.Icon`); clash / thud / whistle feedback; slow-mo tackle replays (`hurl.Replay.TackleSlowMo`); AI uses the same rules (telegraph/cooldown rebalanced); seeded Monte Carlo **26.9 % won, 11.6 % fouls** of 20,000 attempts; live AI-vs-AI match (14 min) **mean logged win chance 0.330**, 7 of 26 won, 0 fouls; `HurlingGame.PT.Tackle.*` |
| **PT P7** | **DONE** | `cormacobroin-msft-pt-p7-be-a-pro` (PR pending, stacked on P6) | `UHurlBeAProTuning` (`DA_HurlBeAProTuning.uasset`) + `UHurlCameraTuning` `Modes\|BeAPro`: Be a Pro mode (Match Setup / pause **Mode** row, `hurl.BeAPro <2-15\|tag\|on\|off>`, `?BeAPro=`; default #11 centre-forward, keeper stays AI); the human stays on his hurler all match (no `LB` / `L3` / `R3` switch, no auto-switch on possession or restarts; 0 frames off him in the live tests); **`A` off the ball = call for pass** (FIFA Pro Clubs): a heard call is a fresh scan + head turn + 0.9 pass-score bonus that lives until the carrier's next real pass decision (cap 4 s; unheard it lapses after 1.5 s), through Phase 2 timing, costs and error (live: answered **0.41 s** after the press; called as he gathers it, answered at his first decision **3.11 s** after the press; not answered into a covered lane); AI teammates keep role leashes (22–34 m by line); AI teammate set pieces go after 1.2 s (sideline cut 1.40 s, puck-out 1.59 s to release), the pro's own after 6 s; hybrid follow cam 4–6 m up / 7–10 m back, weights 1.5 : 1.0, orbiting round the pro (faster and wider when the play outgrows the lens), yaw-rate feed-forward, the pro never off screen + `BALL` / `#N` edge arrows, left stick latched through a camera swing (bent 0.1° through a 90° orbit), D-pad cycle + default in Be a Pro (PT scenario: ball / player **100 % / 100 %** in the 85 % frame at 30/60/144 fps, jitter ≤ 0.236 cm / 0.0191° RMS, max 0.93 cm / 0.141°, 0 reversals, path diff ≤ 1.88 cm, height 4.00–5.00 m, median distance 9.60 m; crossing + puck-out scenario: pro on screen 100 %, held ball 100 %, arrow on every off-screen frame; 4-min AI match ball / pro **95.5 % / 98.8 %** in the 85 % frame, on screen 96.4 % / **99.4 %**, distance p99 10.4 m — the 99 / 99 aim was not reached: 2.8 % of frames have the pair wider than the 55° lens holds); off-ball positioning indicator (role spot, 10 m show / 6 m hide); involvement match rating 3–10 (live HUD + full time); `HurlingGame.PT.Pro.*` + `PT.Camera.Jitter/Framing.BeAPro` (8 red on `ad2a5e7`, 8 green) + follow-up `Pro.StickLatchThroughOrbit`, `Pro.CallLivesUntilDecision`, `Camera.Framing.BeAProCrossing` (3 red on `96ee104`, 3 green) |

---

## Rules & environment notes for the agent

1. **One phase = one branch = one PR** (`pt-p1-camera`, `pt-p2-ai-passing`, `pt-p3-handling-solo-strike`, …).
2. **Every tunable goes into a DataAsset** (`UHurlCameraTuning`, `UHurlAITuning`, `UHurlHandlingTuning`, `UHurlStrikeTuning`, `UHurlTackleTuning`, `UHurlBeAProTuning`). **No magic numbers in `.cpp`.**
3. **Every phase adds automated tests (`HurlingGame.PT.*`)** that fail on the old behaviour and pass on the new.
4. **Verify before changing.** Quote the real current values in the PR.
5. **Units:** metres/centimetres, m/s, degrees, seconds.
6. **Controller-only HUD prompts:** Never display keyboard shortcuts alongside controller prompts in the HUD.
7. **Zero visible popups / foreground disruption:** Always launch build/Unreal/sim commands hidden (`-WindowStyle Hidden` / `CREATE_NO_WINDOW`) at `BelowNormal` priority.
8. **Skip extensive multi-match determinism baselines:** Per Cormac's explicit instruction, do **not** run 20×10-minute `Run-PlaytestSim.ps1` baselines unless explicitly requested — rely on fast automated tests (`HurlingGame.PT.*`) and short targeted spot checks.
9. **Windows UE 5.8.4 UBA build workaround:** UBA's local executor deadlocks `cl.exe`/`link.exe` on Windows here. Export outdated actions with `Build.bat HurlingGameEditor Win64 Development -Project="<uproject>" -WaitMutex -WriteOutdatedActions="<json>"` and execute the action graph directly via Python `subprocess.Popen(..., creationflags=CREATE_NO_WINDOW | BELOW_NORMAL)` using `PrerequisiteActions` / `Id`.

---

## Phase 0 — Investigation report + simulation harness *(DONE)*

### 0.1 Report → `Docs/PlaytestSystemsReport.md`
Documents exact file:line, current values, per-frame update order, and tick groups for Cameras, Replay, AI, Tackling, Passing, Handling rule, Striking, Goalkeeper, and Full input map.

### 0.2 AI-vs-AI simulation harness
- `hurl.Sim.Run <matches> <minutes> <seed>` via `Tools/Run-PlaytestSim.ps1` (`-NullRHI`, fixed 60 Hz, deterministic Chaos, synchronous anim/component ticks, optional `-Workers` sharding).
- Writes `Saved/Sim/<run>.csv` (pass bands, >40 m %, >35 m switches, median receive→release, completion %, shot bands, keeper saves, tackles, fouls) and `<run>_camera.csv`.
- Baseline persisted at `Docs/Baselines/baseline_sim_senior_20x10.csv`.

---

## Phase 1 — Camera: zero judder, ball always framed *(DONE)*

### 1.1 Smoothness metrics and tests (`HurlingGame.PT.Camera.*`)
| Metric | Definition | Target |
|---|---|---|
| Position jitter | camera position minus its own 0.25 s centred low-pass, RMS | < 0.5 cm, max < 2 cm |
| Rotation jitter | same for rotation (angle) | RMS < 0.03°, max < 0.15° |
| Direction reversals | frames where camera velocity flips sign on any axis while moving > 5 cm/s, per minute | < 2 /min |
| Frame-time independence | run the same tape at fixed 30, 60 and 144 fps; compare camera paths | paths match within 5 cm |
| Ball framing | % of in-play frames with ball inside safe frame (inner 85 % of screen) | ≥ 99 % (excluding deliberate cuts) |
| Player framing | same for active player | 100 % |

### 1.2–1.5 Implemented
- `UHurlCameraTuning` (`Content/Ashfield/Data/DA_HurlCameraTuning.uasset`).
- Post-update tick order, smoothed visual root tracking, substepped critically damped springs / exponential half-life decay, 0.3 s half-life velocity filtering, hysteresis gates (≥ 0.5 s dwell), 0.5 s target-switch spring blends, 4 % central dead zone, occlusion spring.
- Unified framing solver (active player + sliotar + drag-matched predicted landing point ramping 0.8→1.0 over final 1.5 s, 25 m/s max speed, 28–55° FOV, ball-priority fallback + off-screen active-player arrow).
- User-selectable modes via D-pad Left/Right & Pause menu: **Pro Angled** (default), **Broadcast**, **End-to-End**; plus 5-step **Zoom Depth** via D-pad Up/Down & `hurl.Camera.Zoom`.
- Fixed-60 Hz timestamped replays with render-time lerp/slerp, unified spring cameras, ≥ 150 cm occlusion clearance, and ≥ 2 s shots cutting on strike/catch.

---

## Phase 2 — Opposition AI: human passing *(DONE)*

### 2.1–2.5 Implemented (`UHurlAITuning` + `Content/Ashfield/Data/DA_HurlAITuning.uasset`)
- **2.1 Reaction & control time:** clean catch `0.25–0.45 s`, ground ball lift `0.45–0.80 s`, under pressure (`≤ 3 m`) `+0.15–0.30 s`, awareness-scaled decision time `0.20–0.60 s`, first-time strikes only on good-height airborne balls while facing target (skill-gated, hard-capped `≤ 25%`).
- **2.2 Realistic pass selection:** forward `140°` vision cone (Club) + teammates scanned in last `1.5 s` (`1–2 s` scan interval with head-turn animation hook); steep distance penalty above `40 m`; cross-field switch (`lateral > 35 m`) gated on `TimeOnBall ≥ 1.0 s` and no opponent within `6 m` + cost penalty; pressure penalty; interception-lane risk; prefer short/medium passes, soloing, or shooting when in range.
- **2.3 Execution error:** deterministic normal direction error `σ = 1.5°–6°`, power error `σ = 4–12%`, mishits `2–6%` (~40% power or skewed) scaled by distance, pressure, speed, weak-side, and skill — applied to **both** AI teams and as assist limits for the human.
- **2.4 Sprinting:** enabled true AI sprinting with stamina drain/exhaustion hysteresis/jog recovery when chasing, making runs, breaking out, or recovering; re-balanced defensive jockey/tackle timing after the passing fix.
- **2.5 Difficulty presets:** `Amateur / Club / Inter-county / All-Star` (default **Club**), applied symmetrically to both sides.

### 2.6 Targets & verified Club results (`Docs/Baselines/pt_p2_ai_club_3x10.csv`)
| Stat | Phase 0 Baseline (Senior) | Phase 2 Club (3×10m) | Target |
|---|---|---|---|
| Median time on ball | `0.200 s` | **`1.367 s`** | ≥ 1.2 s |
| Passes > 40 m | `1.65%` | **`0.19%`** | ≤ 15 % |
| Cross-field switches (> 35 m lat.) | `0.00 /team/10 min` | **`0.00 /team/10 min`** | ≤ 3 /team/10 min |
| AI pass completion | `82.21%` | **`69.48%`** | 65–80 % at Club |

---

## Phase 3 — Handling rule fix + Strike from the solo *(DONE — Cormac's confirmed spec)*

**GAA rules & Cormac's final decision (from `Playtest_Fixes_Plan (1).md`):**
- **Keep the real GAA rule; no arcade option.**
  - *"The sliotar may only be taken once into the hand from the hurley if it was already caught with the hand."* (Caught + 1 return = legal; caught + 2 returns = foul.)
  - If the player did not catch it (e.g., lifted from ground), it can be taken into the hand from the hurley **twice** (lifted + 2 returns = legal; lifted + 3 returns = foul).
  - A **ground bounce starts a new possession** and resets the count.
  - **Soloing is unlimited.** The ball can stay on the hurley for any length of time.
- **Move Strike from the solo (originally 4.1) into Phase 3** so it ships together with the handling rule fix (a player with no hand returns left can still pop-up strike off the hurley).
- **Player-facing clarity & controls:**
  - Small HUD pip showing remaining hand returns (e.g., `✋✋ → ✋ → none`).
  - Controller rumble or audio cue when the last return is used.
  - When no hand returns are left, the **catch input does nothing** (player keeps soloing) and the **strike input always does a pop-up strike off the hurley**.
  - AI respects the exact same rule and uses strike-from-solo when out of returns.
- **Strike from the solo (no catch):**
  - While soloing, the strike input triggers **pop-up + strike off the hurley**: ball is tapped up from the bas to about chest height, then struck. Total time `0.35–0.5 s` from input to contact.
  - Accuracy penalty vs strike from hand: `+20–30%` aim error, scaled down by skill.
  - Animation: use existing strike set with ball starting on the bas; reach warp (`HurlingBallWarper`) handles contact.
- **Code structure & tests (`HurlingGame.PT.Handling.*`):**
  - `PossessionStart` enum: `{Caught, LiftedFromGround, ...}`.
  - `HandReturnsUsed`, reset on: ground contact by the ball, loss of possession, a strike, or a hand-pass.
  - Optional ruleset toggle for temporary rules (e.g., inter-county hand-pass restrictions), not hard-coded.
  - Automated tests for every path: caught+1 legal / caught+2 foul; lifted+2 legal / lifted+3 foul; ground bounce resets; no-returns blocks catch & forces strike-from-solo; strike-from-solo timing & error penalty.

### 3.1 Implemented (`UHurlHandlingTuning` + `Content/Ashfield/Data/DA_HurlHandlingTuning.uasset`)
- **Ledger:** `HurlingMatch::FCarry` holds `EHurlPossessionStart`, `HandReturnsUsed` and `ReturnsLeft()`, with limits from `FHurlHandlingRules::AllowedHandReturns`. A ground lift (`TryCollect` below clean-catch height) starts `LiftedFromGround`; a clean catch or a direct give starts `Caught`. Each frame with no carrier (strike, hand pass, spill, tackle, bounce) resets the ledger, so every new possession starts fresh. An extra return is still the `Third catch` free.
- **Ruleset toggles:** `MaxHandTakes` (default 2: the catch plus one return), `bLiftCountsAsHandTake` (default off) and `bAllowHandPass` (gates every match hand pass). None is hard-coded.
- **Out of returns:** releasing RB holds the solo at the balance point, so the catch input does nothing. HUD pips show returns left beside the carry meter; with none left the solo label reads `NO RETURNS • B STRIKES OFF HURLEY`. Spending the last return plays a `LastReturnRumbleIntensity` / `LastReturnRumbleDurationSec` rumble and an on-screen cue. There is no dedicated audio asset.
- **Strike from the solo:**
  - B or A after the toss leaves the hand triggers `StartPopUpStrike`. The sliotar rises off the bas to `SoloPopUpApexHeightCm` (135 cm) while the existing strike clip plays ahead of its contact event, so input→contact is `SoloStrikeContactSec` (0.42 s, lead ≥ `SoloPopUpMinLeadSec`).
  - A hand pass with a return left still comes back to the hand first.
  - Holding B charges with the sliotar kept on the bas.
  - Input before the toss release (< 0.08 s) is still a strike from the hand.
  - The pop-up arc ends exactly at the strike clip's contact point, where the bas takes over, so the `HurlingBallWarper` reach warp was not needed.
- **Error penalty:** strikes from the hand keep zero aim error (superseded in Phase 4, which gives every match shot the strike error model; the solo scale below now stacks on it). Off the solo, shots and passes go through `SampleMatchStrikeError` with `SigmaScale = ComputeSoloStrikeErrorScale(SkillFactor)`, from ×1.30 at skill 0 down to ×1.20 at skill 1. Solo shots never mishit; solo passes keep the Phase 2 mishit model. The skill currently comes from the match difficulty preset; **per-hurler abilities (individual striking/handling ratings) are a later phase** and should feed the same `SkillFactor` input.
- **AI:** with no returns left the carrier is solo-locked. In open space it keeps soloing unless a pass clears `PreferPassOverCarryScore`. Under close pressure, with a blocked lane, or after `AILockedSoloMaxSec` (3 s) on the bas, it passes if a pass clears `MinUrgentPassScore` and otherwise clears toward goal. Either way the ball is struck off the hurley with the same pop-up; the AI never hand-passes or catches without a return.
- **Tests:** `HurlingGame.PT.Handling.ReturnLedger`, `SoloStrikeError`, `LiftReturnsAndReset`, `SoloStrikeOffHurley` (input→contact 0.35–0.5 s) and `AIOffHurley`. `Hurling.Match.SoloCarry` and the sprint-exit solo shot were updated to the new rule.

---

## Phase 4 — Striking: power, range, goals (`UHurlStrikeTuning`) *(DONE)*

### 4.1 Power and range
- Raise maximum launch speed so a **full, clean, unpressured strike carries about 90–100 m** on default sliotar physics (with drag, at optimal launch angle).
- Power curve: charge time to 100 % = `0.6–0.8 s`; above `90%` charge, aim error rises (risk/reward).
- Launch angle comes from strike type plus the stick's vertical input.

### 4.2 Scoring model targets (unpressured shots by a good striker at Club difficulty)
| Distance from goal | Target point success |
|---|---|
| < 21 m | 85–90 % |
| 21–45 m | 70–80 % |
| 45–65 m (outside the arc) | 50–65 % ("common and relatively easy") |
| 65–80 m (around halfway) | 25–40 % (achievable fairly often with space) |
- Aim error scales with distance, pressure, running speed, weak side and fatigue. Under pressure cuts these figures roughly in half.

### 4.3 Goals and the keeper
- Keeper changes:
  - reaction time `0.2–0.35 s` depending on skill
  - reach/dive limits based on body dimensions
  - shot speed and placement decide save chance; corners and low shots must be beatable
- Target: unpressured close-range shot (`≤ 13 m`, central, struck hard) scores **~50–65 %**, with clear advantage for well-placed shots (low corners).
- Automated test: 200 simulated shots from fixed spots against the keeper, reporting conversion rate per spot (`HurlingGame.PT.Strike.*`).

### 4.4 Implemented (`UHurlStrikeTuning` + `Content/Ashfield/Data/DA_HurlStrikeTuning.uasset`)
- **Measured before (`823517a`):** a full planted strike launched at 35.6 m/s and 33.0° from 1.32 m and carried **93.3 m** in Chaos (predictor 93.4 m; the drag-optimal 42° would have given ~97.5 m). The meter was linear and full after **0.650 s**. Strikes from the hand had no aim error, the right stick did nothing to the strike, and the keeper was a deterministic 1.02 m sweep sphere (0.18 s reaction in drills, none in matches): **40 of 40** live 13 m central goal attempts were saved.
- **Power and range:** `ChargeFromHeldSeconds` is an ease-out meter (`ChargeTimeToFullSec` 0.70 s, exponent 1.6): 90 % after 0.53 s and 100 % after 0.69 s. Above `OverchargeStart` (90 %) every sigma rises linearly to ×1.5 at 100 %; the HUD meter shows the red overcharge zone and a controller-only `RS LOFT / RS DRIVE / RS HIGH / RS LOW` tag. Planted max speed 35.6 → **36.0 m/s**, running 31.2 → 32.0, solo 29.0 → 29.8. The long planted point loft moves 33° → **36°** (moving 27° → 30°), so a full, clean strike carries **97.3–98.3 m** in Chaos (wind clock dependent) and 97.5 m on the predictor; full right stick up (44°) reaches 99.4 m.
- **Launch angle:** strike type sets the base (point 20° short → 36° long with bar clearance, open strike 20°, goal 9° forward with a drag-corrected lift solve to the chosen height); the right stick adds up to +8° or −10° to points, or moves a goal attempt between the bottom (35 cm) and top (205 cm) corners. A human goal aim is magnetised to up to 80 % of the half-width.
- **Shot error (every match strike, AI and human):** lateral miss sigma at the target grows with distance (points `135 + 2.3·d + 0.028·d²` cm, goals `5.0·d` cm), with elevation and power sigmas, scaled by skill (×1.35 → ×0.70), pressure (×1.1 plus 250 cm and a 20 % snatch chance inside 1.5 m), running speed (×1.3), weak side (×1.35), fatigue below 60 % stamina (×1.35), overcharge and the Phase 3 solo penalty (×1.2–1.3). The human gets the same model with a bounded assist (×0.85, capped at 9°/3°/7 %). Draws come from the per-match `MatchAIRng` (re-seeded by `ResetMatch`); practice drills stay error-free.
- **AI:** points use the least power that crosses the line at 6 m (or clears the bar close in) plus 0.04, never pushed into overcharge unless needed; the AI aims off for the wind it reads (40–100 % of the drift by skill, Club 69 %). Unpressured strikers also shoot beyond their preset range (up to +20 m) while `EstimatePointSuccess` ≥ 50 %. Goal attempts are struck at 90 % and placed on the open side, wider with skill and distance, low 35 % / mid 40 % / high 25 %. Set-piece points use the same power solver.
- **Keeper:** reaction **0.35 s → 0.20 s** with skill (Amateur 0.323, Club 0.278, Inter-county 0.236, All-Star 0.206 s). Reach comes from body dimensions (185 cm stature; shoulder 12 %, arm 40 %, dive 45 % of it, plus a 62 cm hurley: 241 cm full stretch, less 60 cm for a ball at the turf and 30 cm overhead, nothing above 2.9 m); 116 cm is covered from the set stance, the rest grows at 14 m/s² once he reacts. Save chance = reach (±20 cm fingertip band) × handling (100 % below 25 m/s → 72 % at 40 m/s, ±skill, −25 % at full stretch), rolled once where the shot crosses his plane, from the position he held at the strike. A beaten keeper still dives. Match keepers hold their set position until they react.
- **Scoring model (Club, unpressured planted AI point attempts within 30° of centre, live wind, 3,000 per band):**

| Distance | Target | Unpressured | Pressured (≤ 1 m) | Ratio |
|---|---|---|---|---|
| < 21 m | 85–90 % | **88.1 %** | 46.5 % | 0.53 |
| 21–45 m | 70–80 % | **77.2 %** | 35.0 % | 0.45 |
| 45–65 m | 50–65 % | **54.7 %** | 26.1 % | 0.48 |
| 65–80 m | 25–40 % | **36.2 %** | 18.5 % | 0.51 |

- **Keeper spots (Club striker and keeper, 200 shots each):** 13 m central hard (90 %) AI placement **57.5 %**; 13 m low corners **86.0 %**; 13 m high corners 79.5 %; 13 m at the keeper 17.0 %; 13 m soft (50 %) 46.5 %; 11 m angled 69.5 %; 20 m central AI placement 43.0 %; 20 m low corners 52.0 %. Live world check: 26 of 40 (**65 %**) 13 m central hard AI shots beat the Club keeper.
- **Tests:** `HurlingGame.PT.Strike.FullStrikeRange`, `ChargeAndLoft` and `KeeperInWorld` (live Chaos world, input-driven, also run on `823517a`), `PowerCurve`, `LaunchModel`, `ScoringBands` and `KeeperSpots` (model). `Hurling.Practice.GoalEnd` now strikes its open-corner goal hard and low (a soft tap into the corner is now within the keeper's reach).

---

## Phase 5 — New passing options *(DONE)*

Adjust to fit the input map, keeping FIFA conventions where possible (controller-only HUD prompts):

| Pass | Input | Behaviour |
|---|---|---|
| **Through ball** | `Y` / Triangle (hold = power) | Aims at a point **ahead of the receiver along their predicted run** (lead = receiver speed × ball travel time) so receiver meets it in stride. Assist level setting: Assisted / Semi / Manual. Receiver AI starts or continues run on release. |
| **Lob / high pass** | `LB + A` / `L1 + X` | Steep launch angle (`40–55°`), lower horizontal speed, drops over defenders into space or onto receiver. Slower, so easier to contest. |

- Errors per 2.3 apply; through balls are more error-prone than standard passes.
- Automated test (`HurlingGame.PT.Pass.*`): through ball to running receiver in open space received in stride `≥ 80%` (Assisted, no defenders).

### 5.1 Implemented (`UHurlPassingTuning` + `Content/Ashfield/Data/DA_HurlPassingTuning.uasset`)
- **Measured before (`09bb0e3`):** `Y` with the sliotar was a carrier shoulder (no pass) and `LB + A` was the plain `A` pass. In a live match it launched at **10.0–10.1°** and **20.5 m/s** across the ground to a teammate 15 m away (`A` alone: 9.9°, 20.8 m/s). The `A` pass (`LinkPass`) takes its flight time from a nominal 19.5 m/s (clamped to 0.22–1.28 s), aims with vacuum gravity compensation and leads only by the receiver's live velocity. On the live drag and wind it reached a 20 m runner's meet point 1.0–1.3 m off (3–7 m/s runs), and a standing receiver was never sent on a run. There was no assist setting. Human pass sigma at Club, 25 m, open play: 0.94° / 2.1 %.
- **Input map:** `Y` / Triangle (action `ThroughBall`, now bound on the controller) is the through ball with the sliotar and the shoulder without it; Phase 6 moves the shoulder to `B`. With the sliotar, `Y` never shoulders (a buffered shoulder is dropped once you have the ball). `LB + A` in open play is the lob; on restarts `LB + A` is still the puck or pass. Pressing `A` while `LB` is held cancels the pending `LB` switch tap, so a lob never switches hurlers. Tapping `LB` (switch), holding it for 0.22 s or more (guard or shield) and holding it through the `B` release (goal) are unchanged, as is the Phase 4 right-stick loft on `B`. HUD: a through-ball meter (`THROUGH BALL • ASSISTED • RELEASE Y` / `HOLD Y FOR POWER`), the chevron marks the locked runner while `Y` is held, the shield label shows `A LOB • B GOAL`, and the pause menu has a **Through-ball Assist** row (`Y`). All prompts are controller-only.
- **Assist level** (user setting, default **Assisted**; pause menu `Y` or `hurl.Pass.Assist assisted|semi|manual`): **Assisted** locks onto the best runner within 50° of the stick (alignment, a run away into space, ground gained, room, distance) and solves the power. **Semi** takes the Assisted aim, but the hold sets the power: a 0.8 s ease-out meter from 13 to 29 m/s at 16°, about 11 m for a tap and 41 m for a full hold. **Manual** plays along the stick with the hold power and no lock; the teammate best placed to reach it runs onto it.
- **Through-ball lead:** a running receiver (faster than 2.5 m/s) continues his run; a standing one starts a 6 m/s run between the pass line and the attack, with a 0.18 s start lag. Lead = run × flight time. The flight time comes from a 20.5 m/s nominal ball speed (0.45–1.9 s), and the launch is solved on the sliotar's own gravity, quadratic drag, Chaos damping and the live wind. The receiver starts or keeps his run on the `Y` release. At the strike he re-plans to the point where the struck ball (error included) drops through his catch band (0.6–1.7 m) closest to his run, and times his speed to arrive with it without stopping or turning back.
- **Lob:** 55° at 10 m or less, easing to 40° at 40 m and beyond. The speed is bisected on the flight model so the ball drops through catch height onto the receiver (or ahead of a runner), aimed off for the wind. With nobody in the stick direction it drops into space 22 m along the stick. Opposition chasers run to the lob's drop point, so it can be contested.
- **Error:** the Phase 2.3 pass model with the human assist bounds; through balls ×1.6 (`ThroughSigmaScale`), lobs ×1.15 (`LobSigmaScale`), and the Phase 3 solo scale stacks. Every draw consumes exactly 9 values from the seeded `MatchAIRng`. Club human, 25 m, open play: through 1.50° / 3.4 %, lob 1.08° / 2.5 %, `A` 0.94° / 2.1 % (AI: 4.29° against 2.68°). The AI uses neither option, so Phase 2 AI passing is unchanged.
- **Results:** in a live Club match with no defenders, 45 seeded Assisted through balls to receivers sprinting at 7.4 m/s were **all caught in stride (100 %)**; the model gives 96.8 % over 2,000 seeded trials with Club human error. Lead = run × flight in all 144 lead cases (0–7 m/s, 12–40 m), with the ball within 0.5 cm of the meet point at catch height. Lob (model): 55.0° and 5.4 m/s across the ground at 8 m, 47.5° and 11.1 m/s at 25 m, 40.0° and 17.4 m/s at 45 m, against 19.5–35.2 m/s for `A`. At 25 m it is 2.4 s in the air against 1.25 s, so a defender covers 8–11 m more to the drop. Live: `LB + A` to a 15 m teammate launched at 52.5–52.8° and 7.7 m/s across the ground (`A`: 9.9°, 20.8 m/s), and 3/3 were caught.
- **Tests:** `HurlingGame.PT.Pass.ThroughBallInStride`, `LobInWorld`, `AssistSetting` and `InputMap` (live world, input-driven, also run on `09bb0e3`); `ThroughBallLead`, `InStrideModel`, `AssistLevels`, `LobLaunch` and `ErrorModel` (model).

---

## Phase 6 — Tackling (`UHurlTackleTuning`, updated per `Playtest_Fixes_Plan (1).md`) *(DONE)*

### 6.0 Core Rule — Ball-State Dispossession State Machine
Checked before every tackle via explicit ball state (`InHand`, `OnHurley`, `StrikeToss`, `Airborne`, `Loose`):
- **`InHand`:** Cannot be won with the stick. Striking at the hand/arm is a **foul** (free to carrier); if it doesn't touch the hand/arm, it's a whiff. Defenders must use a legal side-on shoulder to unbalance or apply **pressure** to force release/solo/strike within the carry limit (with extra error when rushed per 2.3).
- **`OnHurley` (soloing):** Can be won with the stick (flick off the bas, block).
- **`StrikeToss` (thrown up / airborne for strike):** Can be hooked (behind/beside) or blocked (in front). Make the strike toss a real, readable **`0.25–0.4 s` window** from toss to contact (longer when unpressured) so hooks/blocks are skill-based.
- **`Loose` / ground ball:** Ground flick, first-to-ball, shoulder.
- AI defends the same way: close down `InHand`, time flicks for solo, hooks/blocks for strike toss.

### 6.1 Tackle types
| Tackle | Context | Outcome |
|---|---|---|
| **Flick** (stick-on-stick) | beside or in front of a carrier who is **soloing (`OnHurley`)** (against `InHand`: whiff, or foul if it contacts hand/arm) | knocks the ball loose; success from timing + angle |
| **Hook** | behind or beside a player in **`StrikeToss` / winding up to strike** | stops the strike; strong timing window |
| **Block** | in front of a striker at contact (`StrikeToss`) | ball deflects; risk of being struck |
| **Shoulder** (separate button) | side-on, both players going for the ball | knocks opponent off balance; foul if from behind, front-on, or not playing the ball |

- Input: `X` / Square = contextual stick tackle (picks flick, hook or block by relative position and opponent's ball state); `B` / Circle = shoulder; Hold `LT` / L2 = jockey/defensive stance (`DefendHook`).

### 6.2 Feedback
- Context icon above the target showing which tackle will fire, or a **"no tackle" icon when the ball is `InHand`** (toggleable).
- Distinct animations and sounds for success, miss, and foul; clash sound for stick contact.
- Slow-motion option in replays of tackles.
- Fouls whistled consistently with clear on-screen reason ("Pulling", "Striking the hand", "Charge from behind").

### 6.3 Resolution & 6.4 Targets
- Success probability from timing window (`±0.12 s` ideal), approach angle, relative speed, and defender tackling vs carrier `BalanceScale` (from AcceleRATE profiles). All values in `UHurlTackleTuning`.
- Targets: `25–40%` of attempted tackles win the ball; fouls `≤ 20%` of attempts (`HurlingGame.PT.Tackle.*`).

### 6.5 Implemented (`UHurlTackleTuning` + `Content/Ashfield/Data/DA_HurlTackleTuning.uasset`)
- **Measured before (`71a028a`):** `X` against a rival carrier was one poke (reach 1.90 m, 0.85 m vertical, facing dot ≥ 0.20, contact 0.12 s into a 0.56 s action) that spilled the sliotar in every ball state unless the carrier guarded with `LB` on that side (side dot < −0.12). The stick was never a foul. `Y` off the ball was the shoulder (reach 1.55 m): side-on (|dot| < 0.70) above 2.30 m/s it spilled the ball, square-on at speed it was an "Illegal charge", with no from-behind or playing-the-ball check. The AI poked inside 1.42 m once the carrier had held for 0.45 s (telegraph / cooldown: Amateur 0.78 / 2.00 s, Club 0.55 / 1.65 s, Inter-county 0.45 / 1.40 s, All-Star 0.38 / 1.15 s); drill defenders poked after 0.48 s inside 1.70 m. Toss to contact was 0.141 s (point), 0.131 s (goal), 0.121 s (hurley pass), 0.162 s (clear) and 0.172 s (keeper clear); a planted point took 0.202 s from release to contact. `LT` was unused, and there was no tackle icon and no tackle replay. The old rules in the Monte Carlo below: 89.1 % of attempts won the ball (AI 100 %), 4.8 % fouls. Phase 0 sim: 13 attempts, 3 won, 0 fouls in 200 match minutes.
- **Ball state:** `AHurlingPlayer::GetTackleBallState` reads it from the carrier's own state: `StrikeToss` from the committed wind-up of a strike from the hand (any clip with a toss) or a Phase 3 pop-up to contact; `OnHurley` while the ball is off the hand on the bas during a solo; otherwise `InHand`. With no carrier the ball is `Airborne` (passed or struck) or `Loose`. `AHurlingPracticeMode::ResolveContact` checks it again as each tackle lands, for the human and the AI. `UHurlTackleTuning::SelectStickTackle`: `OnHurley` → flick; `StrikeToss` → block within 55° of the striker's front, hook beyond; `InHand` → "no tackle" (a whiff, or "Striking the hand" with a 0.55 / 0.25 / 0.30 chance from the carry-hand side / off side / behind); `Loose` / `Airborne` → no stick tackle (`X` scoops, leaps for a high ball, or ground-flicks a ball a closer rival is going for, within 2.6 m).
- **Resolution** (`ResolveTackle`, exactly 2 draws from the seeded `MatchAIRng` per tackle): base chance (flick 0.62, hook 0.45, block 0.48, shoulder 0.42, max 0.90) × timing (full inside ±0.12 s of the ideal instant, linear to 0 over the next 0.16 s; a hook or block is ideal 0.12 s before the strike's contact, so the ideal span ends at contact and anything later is too late; a flick is ideal as the sliotar sits on the bas) × angle (flick front / beside / behind 1.00 / 0.85 / 0.40, hook 0 / 0.75 / 1.00, block 1.00 / 0.45 / 0) × escape speed (free to 1.5 m/s away, −0.09 per m/s, floor 0.45) × tackling vs `BalanceScale` (skill 0.85–1.15 × tackler / carrier balance, ^0.5 for the stick, ^1.25 for the shoulder, clamped 0.6–1.4) × 1.15 from a set jockey (0.25 s of `LT`). A missed flick more than 0.14 s late is "Pulling" 30 % of the time (a flick from behind 20 %; a hook that late has missed the strike altogether); a failed late block takes the swing 35 % of the time. A shoulder is legal side-on (50–130° round the carrier) while both are playing the ball (in hand, or within 3 m of both); outside that at 2.3 m/s or more it is "Charge from behind", "Frontal charge" or "Not playing the ball"; slower contact is a nudge. A legal charge wins the ball 42 % × speed × balance, otherwise it knocks the carrier off balance. Tackle fouls are frees to the fouled side (penalties in the large rectangle) with the reason on screen. Every press at a carrier in reach is an attempt: if he strikes, passes or loses the sliotar before the tackle lands, or gets out of reach, it is a counted miss (logged with chance 0, "too late" / "out of reach"), never silently dropped.
- **Strike toss:** `BeginStrike` slows the toss-to-wind-up-peak span of the clip (`FHurlStrikeTossWarp`) so toss → contact lasts 0.26 s with an opponent within 2 m, rising to 0.34 s with nobody within 8 m (lerp between). The downswing keeps its 1.65× rate, the toss flies in real time and root motion is remapped, so launch speeds, ranges and charge are unchanged. Hand passes have no toss and the Phase 3 pop-up keeps its 0.42 s input → contact. A planted point now takes 0.401 s from release to contact (0.202 s before).
- **AI, same rules** (`AHurlingPlayer::TickAITackle`, chaser, markers and drill defenders): it never uses the stick on `InHand` and presses instead (forcing the release, solo or strike inside the carry limit), shouldering only side-on (70–110°, 20° inside the legal band) at charging speed; it flicks a solo from within 125° of the carrier's front, and hooks or blocks a strike toss only if it can still land before contact (time to contact ≥ its reaction + the 0.12 s contact delay; once committed it sees the swing through, and turning a hook into a block keeps the timing), timing the press to the ideal instant with skill-scaled reaction (0.22 → 0.10 s) and Gaussian timing error (σ 0.16 → 0.06 s; Club 0.162 s / 0.112 s), drawn twice per plan from `MatchAIRng`. A marker gets the jockey credit only after 0.25 s close to the carrier at jockey pace (≤ 4.5 m/s), like the human's `LT`. Telegraph / cooldown rebalanced: Amateur 0.45 / 1.60 s, Club 0.30 / 1.20 s, Inter-county 0.24 / 1.00 s, All-Star 0.20 / 0.85 s.
- **Input map (controller):** with the sliotar it is unchanged (`A` pass, `Y` through ball, `B` point, `LB + B` goal, `LB + A` lob, hold `RB` solo). Off the ball: `X` / Square = contextual stick tackle at a rival carrier, otherwise scoop / first-to-ball / high-field leap; `B` / Circle = shoulder (still a buffered first-time shot while a pass is on its way to you); `Y` / Triangle = a buffered first-time through ball while a pass is on its way to you, otherwise nothing (it no longer shoulders); hold `LT` / L2 = jockey (`DefendHook` stance, 4.5 m/s cap, faces the carrier; `LB` guard wins if both are held); `LB` tap / hold / goal / lob roles unchanged; `RT` sprint.
- **Feedback:** the context icon above the target reads `X FLICK`, `X HOOK` or `X BLOCK`, or a struck-through ring with `NO TACKLE • B` when the ball is in the hand (on by default; pause menu `X` or `hurl.Tackle.Icon on|off`). The player card shows `JOCKEY` / `JOCKEY SET • X TACKLE • B SHOULDER`. Existing clips (`PokeTackle`, `BlockHook`, `HookBehind`, `ShoulderCharge`, `Nudge`, `HitReactFront/Side`, `StumbleRecover`) and procedural audio: a hurley clash when the sticks meet, a `SW_Tackle` thud for a win, a low thud and whistle for a foul, a swish or turf skid for a miss. Whistled tackles replay at 0.30× for 3.2 s from the side-on broadcast angle with `TACKLE REPLAY • <REASON> • SLOW-MO` (on by default; `hurl.Replay.TackleSlowMo on|off`).
- **Results:** seeded Monte Carlo of 20,000 realistic attempts (Club, AcceleRATE balance, carriers moving 0–6 m/s, 45 % in hand / 33 % soloing / 22 % in a strike toss; AI markers choose and time as above; players time with σ 0.11 s, use `X` from any angle and `B` roughly side-on, and 75 % shoulder rather than swing at a ball in the hand): **26.9 % won, 11.6 % fouls** (AI markers 36.3 % / 1.4 %, players 22.9 % / 15.8 %). Live AI-vs-AI Club match (14 min, seed 120600, `-CheckDeterminism` identical): **26 attempts, 7 won (26.9 %), 0 fouls, mean logged win chance 0.330** (sum 8.58 expected wins). 21 hooks and 1 block landed in the toss (logged chances 0.33–0.49, mean 0.39) and 4 came too late (chance 0). Before the accounting fix, the same AI's late swings were not counted: an 8-minute probe with them counted logged 56 attempts, 36 too late, and the 3-minute check had reported 7 of 10 won from the in-time swings alone.
- **Tests:** `HurlingGame.PT.Tackle.BallStateRules`, `TimingAndAngle`, `ShoulderLegality`, `TossWindow`, `AISameRules`, `MonteCarlo` (model) and `ContextIcon` (live world): built with `HURL_PT6_LEGACY_RED 1` they run the `71a028a` rules and all 7 fail. `InputMap`, `TossWindowInWorld`, `AIRulesInWorld` and `ShoulderFoulsInWorld` (live world, input-driven) use only APIs that exist on `71a028a`; built against its gameplay, all 4 fail. `TimingAndAngle` checks that a hook or block landing after the strike's contact scores nothing, `AISameRules` that the AI does not swing at a toss it cannot reach before contact, and `InputMap` that `X` pressed at a carrier in reach who strikes it away first is a counted "too late" miss. Updated existing tests: `HurlingGame.PT.Pass.InputMap` (`Y` off the ball now makes no contact), `Hurling.Practice.TeamContactLoop` (the rival solos for a seeded `X` flick, `B` is the shoulder), `Hurling.Match.PlaytestFixes` (a seeded side-on shoulder replaces the poke on a ball in the hand) and `Hurling.Practice.FirstTouchRep` (the first-touch budget is 0.16 s plus the new toss window instead of 0.30 s).

---

## Phase 7 — "Be a Pro" mode (after Phases 1–6) *(DONE)*
- Player controls a single fixed hurler for the whole match. Teammates are AI and respond to a "call for pass" button, with positional discipline by role.
- Camera: hybrid behind-and-above follow cam on that player (height `4–6 m`, distance `7–10 m`), using the unified framing solver with player weight `1.5` and ball weight `1.0` so the ball stays visible.
- Off-ball positioning indicator; match rating from involvement.

### 7.1 Implemented (`UHurlBeAProTuning` + `Content/Ashfield/Data/DA_HurlBeAProTuning.uasset`; camera values in `UHurlCameraTuning` `Modes|BeAPro`)
- **Measured before (`ad2a5e7`):** there was no fixed-player mode. In a match the human was moved off his hurler by a tap of `LB` or `L3` (switch), whenever a teammate won the sliotar (`OnCollection` hands him the collector) and at every restart (he was given the home taker, the keeper on a home puck-out, or the nearest hurler). A home set piece waited 6 s for the human before the AI played it. `A` off the ball did nothing (`Pass` with no sliotar). AI teammates chased by nearest player, with no role limit: a full-forward 4.2 m from a loose ball deep in his own half ran in and collected it. The D-pad cycled three views (Pro Angled default, Broadcast, End-to-End). Run on the Be a Pro camera scenario, Pro Angled sat 11.4–22.0 m up (median 11.75 m) and 14.5–62 m from the hurler (median 22.0 m), with the hurler inside the 85 % safe frame 68.7 % of the time and the ball 96.9 %. There was no positioning indicator and no match rating.
- **Entry:** a **Mode** row in Match Setup (`Team play`, or `Pro #2`–`#15` with the position name; D-pad left/right), shown in the pause menu (`B Setup` to change it), the console command `hurl.BeAPro <2-15 | tag (cf, fb, mf…) | on | off>` and the map option `?BeAPro[=shirt or tag]`. The default is #11, centre-forward. The keeper (#1) can't be chosen, so the AI always keeps goal and takes puck-outs. Changing the mode mid-match restarts the match.
- **The fixed hurler:** in Be a Pro `CanSwitchHurler` is false (`LB` tap, `L3` and the `R3` pick do nothing), a teammate winning the sliotar doesn't take control, every restart puts the human back on the pro, and a per-tick guard re-selects him if anything else does. Live: 0 frames off the pro through an `LB` / `L3` tap, a teammate's collection, a sideline cut and a puck-out.
- **Call for a pass (`A` off the ball):** FIFA Pro Clubs uses `A` / Cross off the ball, and `A` had no use here without the sliotar, so `A` it is (with the sliotar it still passes, and `LB + A` still lobs). The call shouts (procedural audio), shows a cue, and has a 0.4 s cooldown. An unheard call lapses after 1.5 s (the Phase 2 scan memory). A teammate carrying the sliotar within 52 m hears it at once: it counts as a fresh scan of the caller (he is seen even outside the 140° vision cone), he turns his head to the caller for 0.45 s, and the caller's Phase 2 pass score gains +0.9 while the call is live. A heard call stays live until the carrier's next real pass decision (one where passing is open to him: after his control and decision time and, unpressured, the 1.48 s minimum carry), at most 4 s after the press (`CallHeardMaxSec`); if that decision picks someone else, or he carries, solos or shoots, the call is spent. The +0.9 lifts an open 14 m pass straight back (score ~0.64) over the 1.45 pass-over-carry bar, but not past a better forward option, and no bonus is added into a lane with interception risk above 0.45 (one marker on the line is ~1.85). Control and decision time, the minimum carry, the AI think interval, every cost term and the Phase 2.3 execution error are unchanged, so there are no instant passes and no passes into covered lanes. HUD: `CALLING`, then `#N HEARD YOU` and `ON ITS WAY`; the log lines `[BeAPro] #N answers the call: pass released … s after the press` and `[BeAPro] #N weighs the call and plays on`. Measured (Club carrier, the pro 14 m directly behind him): uncalled he never passes back; called, the pass is released **0.41 s** after the press; with a rival on the lane the call is heard but not answered (the pro's pass score −3.14). Called 0.3 s before the carrier gathers the sliotar, the call is answered at his first pass decision, **3.11 s** after the press (2.81 s after the catch); with the first version's flat 1.5 s window it lapsed first and was never answered.
- **Positional discipline by role:** in Be a Pro each AI teammate leaves his shape slot to chase, support a breakdown or make an outlet run only for play within his line's leash of that slot (full backs 22 m, half backs 26 m, midfield 34 m, half forwards 26 m, full forwards 22 m). If nobody's role reaches a loose ball, the nearest still goes. The AI never counts on the human to be the one pressing. Measured: with a loose ball deep in the home half, the full-forward 4.2 m from it went back toward his slot (7.6 m away after 1.4 s) and centre-back #6 closed 9.2 m on it.
- **Set pieces, keeper and restarts when the human isn't the natural taker:** the natural taker is unchanged (the nearest home hurler, the keeper on a puck-out). When it is the pro he takes it himself (same inputs as team play), and the AI plays it for him after 6 s. When it is an AI teammate, he plays it after 1.2 s, which leaves time to call for a short one (HUD: `#N takes it • A Call for a short one`); the call goes through the same pass scoring. The human stays on the pro throughout. Measured from the set piece being ready to the ball leaving the taker: sideline cut 1.40 s, puck-out 1.59 s (both include the strike's wind-up).
- **Camera (`EHurlingCameraView::BeAPro`):** a hybrid behind-and-above follow cam on the pro, 5 m up and 8.5 m back at rest, inside the 4–6 m / 7–10 m band. It sits behind him on the line toward the solver's weighted focus (pro 1.5 : ball 1.0), blended with the attacking direction while the play is on top of him (the heading starts to swing once the ball is ~1.5 m off him and is fully on it by ~4 m, so the sliotar is never left between the lens and the pro). When the play swaps sides it orbits round him to the new heading (half-life 0.25 s, up to 90°/s), so it never cuts across him. Pitch and yaw centre the pro's framing box and the play, measured from the live lens. Wider play pulls it back and down to 9.6 m / 4 m before the lens widens from 46° toward 55°. When the pro and the ball outgrow the widest lens, or the orbit trails its heading by 25–70°, the camera spends its headroom: the full 10 m pull, a faster orbit (half-life 0.10 s, 200°/s, 1,200°/s²) and a firmer follow (6,000 cm/s², held while the lens still moves fast relative to the pro, so a swing brakes where it should end), with the orbit's feed-forward lead capped at 2.5 m. A soft leash takes the lens back inside 10 m once it trails more than 0.5 m past it. The lens turns at the eased rate of its own solved yaw (a critically damped rate, half-life 0.07 s, fed ahead of the rotation spring) and tilts with the pro's bearing, so his run, the orbit and a pass across the frame never lag the aim. A high ball first squeezes the pro's box to his centre; play too wide for the lens then turns the yaw to it, but the pitch keeps the pro's height in while they fit the frame on the vertical; and **the pro never leaves the screen**: the turn stops with him 90 % of the way to the edge of the widest lens and the lens opens fully, and whichever of the ball or the pro is then off screen gets an edge arrow (the Phase 1.3 fallback: gold `BALL`, mint `#N`). Puck-outs don't force a ball-only shot. In flight the aim follows the live sliotar with lead room for its climb. Its occlusion check sweeps from the pro against world-static geometry only. It joins the D-pad cycle only in Be a Pro (four views), is the default there, and leaving Be a Pro falls back to Pro Angled. **Left stick:** relative to the camera, read against the yaw latched when the stick is pushed; held there while the camera turns faster than 25°/s, so an orbit doesn't bend the pro's run; re-latched on release, or eased onto the camera (half-life 0.3 s) once it has turned slower than 25°/s for 0.25 s (`UHurlBeAProTuning` Controls). Live: held up through a 90° camera swing in 0.6 s the run bent **0.1°** (96ee104: 73.6°). On the PT camera scenario: ball and player **100 %** inside the 85 % safe frame at 30 / 60 / 144 fps; jitter 0.236 / 0.177 / 0.165 cm RMS (max 0.93 cm) and 0.0191 / 0.0149 / 0.0136° RMS (max 0.141°); 0 reversals; 30 v 60 / 60 v 144 / 30 v 144 fps path difference 0.52 / 1.37 / 1.88 cm; FOV 46–55°; height 4.00–5.00 m (median 4.52 m); distance median 9.60 m (5th–95th percentile 6.62–9.96 m; extremes 5.40–10.47 m where the scenario's hurler changes speed and direction faster than a follow cam can). Live in the world test: 4.00–4.56 m up and 7.47–9.78 m back (median 9.08 m) as the pro runs. The crossing scenario (`Framing.BeAProCrossing`: a teammate plays the ball back over the pro to a teammate 22 m behind him, then a cut to a puck-out from his own keeper 40 m behind him, struck over his head to land 22 m ahead and 19 m wide): the pro on screen **100 %**, the ball inside the 85 % frame **100 %** whenever it is held or at rest, the arrow up on every frame the ball is off screen, height 4.00–4.03 m; the two long balls over his head are framed 66 % (cross-field) and 57 % (puck-out flight) of their flight. The first version kept the pro on screen 59–60 % there (96ee104: 64 %), with no ball arrow. In a 4-minute AI-vs-AI Be a Pro match (seed 120600, #11 played by the AI under the sim spectator, 14,398 live frames): ball inside the 85 % frame **95.5 %** (on screen 96.4 %), the pro **98.8 %** (on screen **99.4 %**), both 95.4 %; height 4.00–4.98 m; distance median 8.97 m (5th–99th percentile 7.61–10.43 m, max 11.2 m). 96ee104 gave ball 97.1 % (98.1 %), pro 95.3 % (96.2 %), both 93.5 %, distance up to 12.9 m. Of the ball's 4.5 % of misses, 2.8 % of frames have the pair wider than the 55° lens can hold from where the camera is (1.8 % mid-orbit, mostly a ball in the air crossing behind the pro), 1.3 % are the lens lagging and 0.4 % at the frame's edge; the pro's 1.2 % are mostly mid-orbit with the ball in the air (0.5 %). Before the orbit and puck-out changes the run gave 86.9 % / 78.2 %.
- **Off-ball positioning indicator:** the target is the pro's slot in the same team shape the AI teammates use (with the free rival a defender should mark). It shows once he is 10 m or more from it, clears inside 6 m, and stays off while he is on the ball, within 10 m of it or play is stopped. HUD: a ring on the pitch at the spot, an edge arrow when it is off screen and `POSITION • N m`. Measured: target = role spot (0 cm apart), shown at 50.4 m, cleared on the spot, off beside the ball.
- **Match rating from involvement (3.0–10.0, base 6.0):** touches (+0.06 each, up to +1.0), completed passes (+0.10) and lost ones (−0.20), shots (+0.04), points (+0.40) and goals (+0.90), tackles won (+0.30) and missed (−0.03), frees conceded (−0.35), being dispossessed (−0.25), answered calls (+0.05), positioning ((in-position share − 0.6) × 1.5, phased in over 60 s off the ball; in position = within 10 m of the role spot or 12 m of the ball) and an involvement penalty of up to −0.8 below 1 on-ball action a minute (phased in over 120 s). Shown live under the camera badge (`BE A PRO • #11 Centre-forward • RATING 6.2`) and at full time with the breakdown and stats. Measured: 10 busy minutes rate 9.10, 10 minutes as a passenger 4.67; live, a touch and a completed pass took the pro from 6.00 to 6.17.
- **Tests:** `HurlingGame.PT.Pro.FixedPlayerAndRestarts`, `CallForPass`, `PositioningIndicator`, `TeammateDiscipline`, `RatingRespondsToInvolvement` and `CameraRig` (live world, input-driven where the human acts; entry through `hurl.BeAPro`), plus `HurlingGame.PT.Camera.Jitter.BeAPro` and `Framing.BeAPro` in the Phase 1 camera framework. Built with `HURL_PT7_LEGACY_RED 1` against the `ad2a5e7` gameplay, **all 8 fail**; on this tree all 8 pass. The follow-up pass on the playtest risks adds `HurlingGame.PT.Pro.StickLatchThroughOrbit`, `CallLivesUntilDecision` and `HurlingGame.PT.Camera.Framing.BeAProCrossing`: built against `96ee104` (with `HURL_PT7_FOLLOWUP_RED 1` for the camera test, which has no ball arrow to read there) **all 3 fail** (run bent 73.6°; the call lapsed unanswered; pro on screen 64 %, no arrow), the crossing test also fails on the reconstructed first-version camera (pro on screen 59–60 %, no arrow), and on this tree all 3 pass.

---

## Order summary
```
AAA P0–P8 (DONE on a7ca324)
  ─► PT P0 report + sim (DONE, PR #1)
  ─► PT P1 camera (DONE, PR #2)
  ─► PT P2 AI passing (DONE, PR #4)
  ─► PT P3 handling rule + strike from the solo (DONE)
  ─► PT P4 striking power/range/keeper (DONE)
  ─► PT P5 passing options (DONE)
  ─► PT P6 tackling (ball-state rules) (DONE)
  ─► PT P7 Be a Pro (DONE)
```
