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
| **PT P4** | **NEXT** | `pt-p4-striking-keeper` | Striking power/range (90–100 m), scoring model targets, goalkeeper reaction/reach/dive model (`UHurlStrikeTuning`) |
| **PT P5** | Pending | `pt-p5-passing-options` | Through ball (`Y`/Triangle) & Lob/high pass (`LB+A`) |
| **PT P6** | Pending | `pt-p6-tackling` | Ball-state dispossession rules (Section 6.0), contextual stick tackle (`X`) + shoulder (`B`) + jockey (`LT`), context/no-tackle icon (`UHurlTackleTuning`) |
| **PT P7** | Pending | `pt-p7-be-a-pro` | Be a Pro fixed single-player mode + hybrid follow cam + match rating |

---

## Rules & environment notes for the agent

1. **One phase = one branch = one PR** (`pt-p1-camera`, `pt-p2-ai-passing`, `pt-p3-handling-solo-strike`, …).
2. **Every tunable goes into a DataAsset** (`UHurlCameraTuning`, `UHurlAITuning`, `UHurlHandlingTuning`, `UHurlStrikeTuning`, `UHurlTackleTuning`). **No magic numbers in `.cpp`.**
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
- **Error penalty:** strikes from the hand keep zero aim error. Off the solo, shots and passes go through `SampleMatchStrikeError` with `SigmaScale = ComputeSoloStrikeErrorScale(SkillFactor)`, from ×1.30 at skill 0 down to ×1.20 at skill 1. Solo shots never mishit; solo passes keep the Phase 2 mishit model. The skill currently comes from the match difficulty preset; **per-hurler abilities (individual striking/handling ratings) are a later phase** and should feed the same `SkillFactor` input.
- **AI:** with no returns left the carrier is solo-locked. In open space it keeps soloing unless a pass clears `PreferPassOverCarryScore`. Under close pressure, with a blocked lane, or after `AILockedSoloMaxSec` (3 s) on the bas, it passes if a pass clears `MinUrgentPassScore` and otherwise clears toward goal. Either way the ball is struck off the hurley with the same pop-up; the AI never hand-passes or catches without a return.
- **Tests:** `HurlingGame.PT.Handling.ReturnLedger`, `SoloStrikeError`, `LiftReturnsAndReset`, `SoloStrikeOffHurley` (input→contact 0.35–0.5 s) and `AIOffHurley`. `Hurling.Match.SoloCarry` and the sprint-exit solo shot were updated to the new rule.

---

## Phase 4 — Striking: power, range, goals (`UHurlStrikeTuning`)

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

---

## Phase 5 — New passing options

Adjust to fit the input map, keeping FIFA conventions where possible (controller-only HUD prompts):

| Pass | Input | Behaviour |
|---|---|---|
| **Through ball** | `Y` / Triangle (hold = power) | Aims at a point **ahead of the receiver along their predicted run** (lead = receiver speed × ball travel time) so receiver meets it in stride. Assist level setting: Assisted / Semi / Manual. Receiver AI starts or continues run on release. |
| **Lob / high pass** | `LB + A` / `L1 + X` | Steep launch angle (`40–55°`), lower horizontal speed, drops over defenders into space or onto receiver. Slower, so easier to contest. |

- Errors per 2.3 apply; through balls are more error-prone than standard passes.
- Automated test (`HurlingGame.PT.Pass.*`): through ball to running receiver in open space received in stride `≥ 80%` (Assisted, no defenders).

---

## Phase 6 — Tackling (`UHurlTackleTuning`, updated per `Playtest_Fixes_Plan (1).md`)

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

---

## Phase 7 — "Be a Pro" mode (after Phases 1–6)
- Player controls a single fixed hurler for the whole match. Teammates are AI and respond to a "call for pass" button, with positional discipline by role.
- Camera: hybrid behind-and-above follow cam on that player (height `4–6 m`, distance `7–10 m`), using the unified framing solver with player weight `1.5` and ball weight `1.0` so the ball stays visible.
- Off-ball positioning indicator; match rating from involvement.

---

## Order summary
```
AAA P0–P8 (DONE on a7ca324)
  ─► PT P0 report + sim (DONE, PR #1)
  ─► PT P1 camera (DONE, PR #2)
  ─► PT P2 AI passing (DONE, PR #4)
  ─► PT P3 handling rule + strike from the solo (DONE)
  ─► PT P4 striking power/range/keeper (NEXT)
  ─► PT P5 passing options
  ─► PT P6 tackling (ball-state rules)
  ─► PT P7 Be a Pro
```
