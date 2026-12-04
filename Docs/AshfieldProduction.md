# Ashfield production reference

## Adult hurler movement and UE5 scale

**Scale: 1 Unreal unit (UU) = 1 cm.** The current pitch is 145 m by 85 m (14,500 by 8,500 UU). Measure travel on the ground plane, from the movement start, not from stick press to animation end.

The measurements below are from **elite senior male hurlers**, not universal limits or role-specific caps. Collins et al. tested 41 adult inter-county players; the split ranges are the lowest and highest **positional means** in Table 2, not individual ranges. Young et al. collected GPS data on 51 hurlers across 18 competitive games, and measured peak speed separately in a 40 m test.

| Human benchmark | Published result or derived quantity | UE5 equivalent |
|---|---:|---:|
| Start to 5 m | 0.99–1.02 s | 500 UU after about 1 s |
| Start to 10 m | 1.75–1.81 s | 1,000 UU |
| Start to 20 m | 3.02–3.04 s | 2,000 UU |
| First 5 m: constant-acceleration equivalent from rest | 9.61–10.20 m/s², derived as twice the distance divided by time squared | 961–1,020 UU/s²; **not** measured peak acceleration or a whole-sprint rate |
| Match sprint threshold in Young et al. | 22 km/h | 611 UU/s |
| Mean peak speed in the 40 m test | 31.5 ± 1.5 km/h | 875 ± 42 UU/s |
| Example span of sprint lengths observed in match play | 7–33 m above the study's sprint threshold | 700–3,300 UU; excludes the run-up |

Sources: [Collins et al., *Anthropometric and Performance Characteristics of Elite Hurling Players*, Table 2](https://researchonline.ljmu.ac.uk/id/eprint/3189/) and [Young et al., *The match-play sprint performance of elite senior hurlers during competitive games*](https://doi.org/10.1371/journal.pone.0215156).

| Ashfield movement from rest | Speed cap | Acceleration at full input | Ground travel at 1 / 2 / 3 s | Time to 5 / 10 / 20 m |
|---|---:|---:|---:|---:|
| Current full-stick run | 560 UU/s (20.2 km/h) | 2,650 down to about 2,176 UU/s² at cap | 499 / 1,059 / 1,619 UU | 1.00 / 1.90 / 3.68 s |
| Current full-stick, full-trigger sprint | 770 UU/s (27.7 km/h) | 2,650 down to 1,950 UU/s² | 650 / 1,420 / 2,190 UU | 0.81 / 1.45 / 2.75 s |
| Proposed sustained, off-ball sprint benchmark, not shipped | Cap near 875 UU/s (31.5 km/h) | Fit a diminishing curve to the timed gates above; do not extend the 5 m equivalent acceleration | Use timed ground gates rather than a single cap as acceptance criteria | About 1.00 / 1.77 / 3.03 s |

The current rows numerically integrate the speed-dependent acceleration in `HurlingPlayer.cpp` for a straight, level sprint or run with immediate full input, no cut, no contact, and no animation delay. They are estimates, not measured UE tick traces. The game accelerates faster than the tested athletes over the first 10 m, despite having a lower maximum speed. **Do not raise the cap alone.** Keep the approved live controls; for the next movement pass, log times at 500, 1,000 and 2,000 UU and compare acceleration, sustained off-ball pace, and carrying separately.

## Asset build table

The shot references set the visual target, not a licence to reuse their players, logos, footage or art. Make or source original, redistributable assets. Judge them in the low broadcast view and in a close shot, with the sliotar and hurleys still readable.

| Priority | Assets to craft | Texture and UE5 plan | Current delivery / quality bar |
|---|---|---|---|
| P0 | Pitch: mown surface, worn goalmouths, paint and sidelines | Native 4K turf albedo, normal and roughness; world-space variation, mipmaps. Use separate worn patches and keep paint sharp at distance. | **4K turf delivered.** Wear masks and uneven grass edge still to craft. No obvious tiling from broadcast height. |
| P0 | Adult hurler base: varied silhouettes, hands, boots, socks, kit | Shared skeletal rig with skinned LODs. 4K hero kit and skin master sets; reuse material instances and lower mips for standard broadcast players. | Replace assembled prototype body. Require plausible proportions and readable kit colours, number and turn silhouette. |
| P0 | Hurling locomotion and contact animation | Walk/run/sprint steps, plants, turn and stop; scoop, carry, solo, receive, handpass, low strike, point strike, block and shoulder. Blend on the common rig and author contact notifies. | Prototype actions exist. Plant foot stays grounded, and the hands, hurley and ball meet on pickup, catch and strike. |
| P0 | Hurley, sliotar, helmet and cage | Shared 2K equipment atlas with wood grain, stitched leather, grip tape and roughness; 4K masters only for close-ups where useful. | Replace prototype props with match-scale meshes; keep ball tracking and correct impact points. |
| P0 | Keeper and goal end | Keeper stance, set, reach, low save, dive, recovery and clearance; net, backstop and posts with simple gameplay collision separate from render mesh. | Existing keeper and playable nets remain. Add grounded save motion and credible net tension without changing scoring. |
| P1 | Modular Irish club stand and perimeter | Nanite where geometry warrants it; shared 2K–4K concrete, roof and seat trim sheets, railings, tunnels and local lettering. | New match-day lighting and boards delivered. Build the terraces as a believable structure rather than repeated blocks. |
| P1 | Crowd and flags | Shared outfit/face atlases, colour variants, dense visible seating, cheap distant silhouettes and short cheering motion. Nanite on the opaque instanced crowd mesh; don't assign a 4K map per spectator. | Instanced Nanite crowd delivered. Add age/body variation, grouped behaviour, flags, and movement without hurting frame pacing. |
| P1 | Broadcast package and ambience | Original score bug, radar, named-player indicators; looped crowd beds, sparse reactions, strike sounds, boots and wind. Use UI vectors rather than 4K raster panels. | Compact drill HUD and field audio exist. Add layered match atmosphere and preserve readable controller prompts. |

Use 4K master textures where a close camera can resolve the detail, not as a blanket setting. At full resolution with mipmaps, an approximate three-map 4K set is **43 MiB** of GPU texture data if albedo and packed masks use BC1 and normals use BC5. Actual formats and streaming residency vary. Check the texture pool, GPU frame time, shader compilation, and long-shot visibility in the real DX12 playtest before multiplying the asset count.
