# Crowd, flags and match-day people: sources and licences

Everything in the crowd kit is either authored by the build scripts in this repository or derived from CC0 data. There are no
portraits, likenesses, real club or county crests, sponsor logos, brand marks or ripped game assets anywhere in it. The club
identity is the fictional "Ashfield"; flag, banner and jersey designs (hoops, halves, sashes, abstract rings) are original.
Colours are not marks, so county-style colour pairs (maroon and white, blue and gold, ...) are used freely.

## Body shapes (MakeHuman, CC0)

* Base mesh: [MakeHuman `base.obj`](https://github.com/makehumancommunity/makehuman/blob/a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/3dobjs/base.obj),
  pinned commit `a8bc2d54ff0ac92e78ff71431b1023eda42bf482`, SHA-256 `8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c`.
* Macro targets: `macrodetails/{caucasian,african,asian}-{male,female}-{baby,child,young,old}.target` and
  `macrodetails/universal-{male,female}-{baby,child,young,old}-{min,average,max}muscle-{min,average,max}weight.target` from the same
  commit. Every download is verified against the git blob SHA-1 and size recorded by the GitHub contents API
  (`Tools/BuildCrowdMakeHumanPins.json`, regenerated with `python Tools/MakeHumanVariants.py --refresh-pins`).
* Licence: MakeHuman's `LICENSE.md` section C releases the base mesh, targets and modifiers under CC0 1.0. Only this data is used;
  none of MakeHuman's AGPL program code is copied. `Tools/MakeHumanVariants.py` blends the targets with gender x age x ethnicity x
  muscle x weight products, the same arithmetic MakeHuman documents, to make nine body types.
* Transformation: the nine blended OBJ files are scaled to their recipe stature, rigged with the shared deform skeleton
  (`Tools/BuildCrowdCommon.py`), clothed with original garment shells (`BuildCrowdGarments.py`), posed, decimated and baked.

## Procedural textures (authored here)

Skin, hair, fabric, jersey, denim, leather and rubber textures are synthesised in `Tools/BuildCrowdPaint*.py` from deterministic
noise; flag and banner cloth is painted in `Tools/BuildCrowdFlags.py`. The palette colours are original values chosen for this
project. No scanned or photographic pixel is copied into a shipped texture; the ambientCG fabrics below were only studied as
luminance and weave references while tuning the procedural fabric detail.

## Downloaded sources (never committed; fetched by `Tools/BuildCrowdSources.py`)

<!-- BEGIN LEDGER -->
| Asset | Source | Archive | Bytes | SHA-256 | Licence | Used for |
|---|---|---|---:|---|---|---|
| [overcast_soil_puresky](https://polyhaven.com/a/overcast_soil_puresky) | Poly Haven | `2k hdr` | 4,568,000 | `5414e1ac0c35e451d28595b2a2cba05e2ca301fdeb755b0a469408443093dafc` | CC0 1.0 | flat overcast Irish daylight for QA renders |
<!-- END LEDGER -->
