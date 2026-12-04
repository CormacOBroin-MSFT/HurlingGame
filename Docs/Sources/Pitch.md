# PitchKit sources and licences

Everything the pitch, goals, nets, sliotar, furniture and environment build uses from outside this repository is
**CC0 1.0** (public domain dedication) and is fetched, verified and transformed by `Tools\BuildPitch.py`. Raw downloads
live in `Saved\PitchKit\downloads` and are **not** committed. Every other asset is authored in this repository by the
scripts in `Tools\BuildPitch*.py`; no ripped, trademarked or licensed material, portrait or likeness is used.

Reference photographs (for shape, colour and proportion only, never copied into an asset): GAA Official Guide Part 2
(goalpost, crossbar and net rules: posts at least 7 m tall and 6.5 m apart, crossbar 2.5 m, net support at crossbar
height), the manufacturers' description of sliotar construction (diameter 69-72 mm excluding the rib, rib height
1.8-2.6 mm, width 3.6-5.4 mm), and a Wikimedia Commons photograph of a sliotar seen for proportions only.

## Downloaded CC0 sources

| Source | Version / URL | Licence | SHA-256 of the download | What the build does with it |
|---|---|---|---|---|
| ambientCG **Grass008** (4K-JPG zip) | https://ambientcg.com/a/Grass008 , file `Grass008_4K-JPG.zip` (153.4 MB) | CC0 1.0 (https://docs.ambientcg.com/license/) | `89f9c910f68ea9799a13f54ebd921f2436666de76d2797231a6b6fdfc5eeb83c` | Colour, NormalGL, Roughness, AmbientOcclusion and Displacement JPGs (4096 x 4096) become the tileable mown-turf layer: colour graded in linear light so the mean matches the exposure of the existing turf (`T_PitchGrass_BC`), normal kept as OpenGL (`T_PitchGrass_N`), AO / roughness / height packed (`T_PitchGrass_ORH`). |
| Poly Haven **baseball_playground** `diff`, `nor_gl`, `rough`, `ao`, `disp` (4k JPG) | https://polyhaven.com/a/baseball_playground , files under https://dl.polyhaven.org/file/ph-assets/Textures/jpg/4k/baseball_playground/ (by Guillaume Monsergent) | CC0 1.0 (https://polyhaven.com/license) | diff `21aea9d911ebca946011546b2e25ec6ab114611327d8411e09b51a8c92ce156a`, nor_gl `883b541a65fdc5b76faec3f1d59cad664cb9e14f2b88c9753d1e4c3a224166fd`, rough `b3efcec4e8eaf1c9182c6752c4cb1c95b5bf8fec5464e645269e396b8becb444`, ao `a48f077aa4953c5e216036963e265d83bdff76ecaa78d7589b9f684b6e51fecd`, disp `90bb664d3c3a53167c369f326a56bfd0cc18250999bce83deb17989aea4b87fa` (Poly Haven md5s match the API: `14cb20ea...`, `9d7ededa...`, `1f71b582...`, `dac27767...`, `f357a672...`) | The bare, trampled soil that shows through worn goalmouths and the centre spot: graded to a drier mid brown (`T_PitchSoil_BC`), normal (`T_PitchSoil_N`), packed AO/roughness/height (`T_PitchSoil_ORH`). |

`BuildPitch.py fetch` re-downloads any missing file, compares it with the SHA-256 pinned in the script and aborts on a
mismatch. Further sources are appended here as later phases (leather, furniture, trees) use them.

## Authored here (reproducible, deterministic seeds)

* Pitch control maps `T_PitchMacro_M` (wear, colour patches, boot scuffs and divots, dryness) and `T_PitchVariation_M`
  (tileable noise): procedural numpy, fixed seeds, from the pitch constants of `Source\HurlingGame\HurlingPractice.h`.
* Pitch markings: analytic line and arc layout in `M_PitchTurf`, generated from `BuildPitchCommon.pitch_lines()`. The
  13 m, 20 m, 45 m and 65 m labels use the same paint coverage and wear, with no separate texture to align.
* Goal posts, padding, net supports, ground sleeves, ball-stop net frame, goal net and ball-stop netting meshes; textures
  `T_GoalPaint_*`, `T_GoalPad_*`, `T_NetGoal_*`, `T_NetBackstop_*` (procedural paint, vinyl, knotted square mesh).
* Sliotar mesh (tennis-ball seam, rib, stitches) and leather/print/wear textures `T_Sliotar_*` (procedural pebble grain;
  the printed monogram is an original geometric mark, not a real club or sponsor mark).
