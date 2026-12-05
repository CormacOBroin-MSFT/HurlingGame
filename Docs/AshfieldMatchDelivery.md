# Ashfield: complete local match

## What this release has to do

Ship a Windows game that goes from team selection to the final score of a controller-playable, offline 15-a-side hurling match at Ashfield Park. The baseline already has 30 actors, two halves, two nets, a clock, basic positional AI and camera presets. The work is to make the match feel like a game rather than an editor drill: choose sides, win and use the sliotar, understand a stoppage, restart play, finish a match and play again.

Use the [GAA Official Guide, Part 2](https://www.gaa.ie/api/images/image/upload/t_q-best/prd/o84sxxz0cafm45kjylyw.pdf) for hurling's possession, scoring and restart rules. Keep the 15-player structure and goals-plus-points scoring. Use original club identities, not the teams or logos in the visual references. This is a local exhibition release; online multiplayer, career, licensed rosters, substitution/yellow-card administration, and additional venues are separate projects. Short halves, a more forgiving carry allowance, and controller-assisted set-piece execution are intentional adaptations; document them rather than claiming exact refereeing.

| Milestone | Work and order | Exit gate |
|---|---|---|
| 1. Camera and controls | Add the low behind-play view, keep the long-shot view, map the stick relative to the selected angle. | A near hurler is legible with the far H-goal in the same frame; long shots remain readable; the attack axis follows the half. |
| 2. Kick-off to full-time | Add a controller team setup, distinct shirts, timed halves and difficulty choices, pause/resume, a final score and rematch. Keep the three practice drills accessible. | Start with two different clubs and 15 numbered players each; reach both halves and full-time; restart without stale scores, duplicate players or a lost camera choice. |
| 3. Laws and restarts | Complete the carry/solo limits, legal hand pass scoring rules and foul consequences. Separate staging a restart from putting the ball back in play so the taker can aim and opponents cannot steal it. | Overcarry and a third catch award a free; score, wide, sideline, 65 and contact lead to the right team and spot; a restart releases once, including with unattended AI. |
| 4. Team behaviour | Make short support options and wide outlets available, mark dangerous runs, pursue the path of a loose or flying sliotar, and base the AI's whether-to-shoot decision on range, pressure and difficulty. | The two keepers and both outfields can use the same laws. Match flow progresses without inputs; the difficulty changes decisions, not the player's shot physics. |
| 5. Playable build | Re-run the rules, controller, shot-origin, net, camera and complete-match checks. Review real DX12 play, then cook and stage the Windows game with public assets only. | Launch the staged executable without the editor and enter a match. Keep a reproducible build command, exact playtest path and a playable escape route if a setting or asset is unavailable. |

The order matters: build the entry and finish flow before tuning AI; finish possession and restart transitions before evaluating match balance. Keep a commit at each verified milestone. Test at least one short match across halftime, one start with alternate clubs, and one 45 m attempt in Upfield and Shot Follow. Guard against the highest-risk faults: lost or double-scored sliotars at boundaries, an AI carrier holding forever, switching into the wrong player or camera, and assets that load in the editor but are missing from the cook. Check a full crowd with 30 players; report the tested hardware and any performance limitation rather than assuming an AAA frame rate from a still.

## Laws, inputs and release checks

| Area | Release behaviour | Evidence to collect |
|---|---|---|
| Teams and presentation | Four original clubs, 15 numbered players each, distinct strips, both keepers, three opposition difficulties and selectable half lengths. Display the correct teams and results in the live HUD and end screen. | Change both clubs, choose a short half, pause and resume, take the rematch and return to setup without keeping old scores or squads. |
| Possession | In hand, both teams get 11.5 m or 2.2 seconds, whichever comes first: roughly six running steps. Balancing on the bas with RB does not use that budget. A recatch starts a fresh meter, but a third catch without playing away still gives a free. Charging uses the meter; a committed shot's wind-up does not. | Sprint in hand beyond the previous allowance and strike; hold still or run past the new limit to give away a free. Sprint farther in a solo, and verify a queued shot does not waive the third-catch free. |
| Contact and match events | Side-on shoulder challenges can win the ball; a charge from the front/back at speed can be penalised. Move defending fouls inside the 20 out to that line and award a centred penalty for an illegal charge inside the large rectangle. | Exercise the mark at both pitch ends. Check the taking team, keeper positioning, and low shot on B at a penalty. |
| Restarts | Puck-outs start from the hand, with receivers on the taker's team held off for the first 13 m. Sidelines, 65s, frees and penalties use a ground stroke at the marked spot. The aim can change without running off the mark; control resumes when the sliotar is struck. | Take a puck-out, let an AI cut a sideline, verify planted boots and bas contact at the mark, and watch a defender's last touch become a 65. Staged restarts have a bounded timeout. |
| Team AI | Use pressure and range to choose a shot, pass, solo or clearance. Give the carrier two outlets; on defence, assign different nearby attackers and pursue the expected ball path. Difficulties change opposition decision time, range, and pursuit intensity. | Play through a loose-ball scramble and a keeper restart; verify an unattended match progresses and the restart clock cannot lock the game. Tune against playtest results, not artificially boosted ball speeds. |
| Camera and strike readability | Preserve all four camera views. The puck-out camera clears the defending net, follows the launched sliotar and stays near the contest. Tap LB for the closest hurler; R3 and the right stick preview a different teammate to take over with LB. | Check ball framing beyond 13 m, a switch to the landing area without R3 and a directed switch with it. Check the same long point in Upfield and Shot Follow and both attacking ends. |

Standard GAA hurling limits a hand carry to four consecutive steps or the time it takes to make four steps. Running with the sliotar balanced or hopping on the hurley is allowed. A player who has already caught it can put it on the hurley and take it back into the hand once. Our previous 4.6 m or 1.45-second cap cut a full-speed carry short; the new budget is closer to the [six-step rule trialled in the Fitzgibbon Cup league stage](https://www.gaa.ie/article/trialling-of-hurling-rule-enhancements-begins). The game measures distance and time rather than counting individual footfalls.

This release models common match outcomes, not a complete refereeing simulator. It omits advantage, cards, substitutions, every technical foul, and the optional penalty run-up. The taker gets one assisted ground strike instead of choosing between a lift and a cut, and untouched dead-ball clocks are bounded so an unattended session can advance. Keep those assumptions explicit when tuning.

## Reproduce the release

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Stage-Ashfield.ps1 -Stage Saved\StageStrike -Sync -Build -Test -Filter Hurling -MatchHalfSeconds 15
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Package-Ashfield.ps1
```

The package script builds from `Saved\StageRelease`, excludes local likenesses, and stages the match data plus cooked assets under `Saved\WindowsPlaytest`. For release review, start from the executable's setup screen, choose two clubs and head into a match. Try a point from distance, a low finish, a shoulder challenge and a restart. Confirm the full-time result and a rematch. Save the captured match view and note the expected differences from a regulated match in the handoff.

Release review used UE 5.7.4 and the Windows package on a Ryzen 7 7800X3D / RTX 4070 Ti SUPER machine. Run the automation with short halves to exercise the transitions without waiting for regulation time. The DX12 review includes all 30 hurlers, the crowd, both halves and goal-end camera movement at 1920 x 1080; a fixed-step capture is not a frame-pacing certification.
