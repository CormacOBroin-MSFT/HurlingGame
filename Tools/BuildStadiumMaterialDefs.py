"""Material definitions shared by the Blender QA renders and the Unreal import (plain data, no bpy / unreal imports).

One master material per surface family in Unreal (see ImportStadium.py); these tables hold the per-instance parameters.
Slot names in the FBX are ``Stadium_<Name>`` and the Unreal instances are ``MI_Stadium_<Name>``.
"""

import BuildStadiumConfig as C

TEAL = (0.025, 0.30, 0.32)       # mid-saturation club teal (linear)
GOLD = (0.95, 0.66, 0.08)
WHITE_PAINT = (0.80, 0.81, 0.79)
CHARCOAL = (0.07, 0.075, 0.08)

SURFACE_DEFAULTS = dict(
    tile_w=200.0, aspect=1.0, tint=(1.0, 1.0, 1.0), normal=1.0, rough_scale=1.0, rough_bias=0.0, metal_scale=0.0, metal_bias=0.0,
    macro=0.45, dirt=1.0, dirt_color=(0.075, 0.065, 0.055), wear=0.5, wear_tint=(1.18, 1.15, 1.10), moss=0.5, ao=1.0,
    min_albedo=0.05,
)

# name -> texture set (T_Stadium_<set>_BC/N/ORM) plus parameter overrides.  Source albedo means (linear): ConcreteWall .48,
# ConcreteTread .31, Tarmac .20, Render .52, RoofSheet .33, SteelGalv .55 (metal), SteelDark .12 (metal), SteelPainted .97 (a polished
# silver metal, so painted uses below turn metallic off and add a roughness bias).  Nothing may fall below min_albedo (linear).
SURFACES = {
    "ConcreteWall": dict(set="ConcreteWall", tile_w=110.0, aspect=0.5, tint=(0.93, 0.93, 0.91), macro=0.55, dirt=1.0),
    "ConcreteTread": dict(set="ConcreteTread", tile_w=200.0, tint=(1.08, 1.08, 1.05), macro=0.5, dirt=0.9, rough_bias=0.04),
    "Tarmac": dict(set="Tarmac", tile_w=250.0, tint=(0.95, 0.95, 0.95), macro=0.6, dirt=0.8, wear=0.0),
    "Render": dict(set="Render", tile_w=200.0, aspect=0.5, tint=(0.95, 0.95, 0.92), macro=0.4, dirt=1.0),
    "Brick": dict(set="Brick", tile_w=200.0, aspect=0.5, macro=0.5, dirt=1.0),
    "Timber": dict(set="Timber", tile_w=80.0, tint=(0.9, 0.85, 0.8), macro=0.3, dirt=0.8),
    "SteelGalv": dict(set="SteelGalv", tile_w=100.0, metal_bias=0.0, metal_scale=1.0, tint=(0.95, 0.96, 0.98), macro=0.5, dirt=0.7, wear=0.8),
    "SteelGalvFence": dict(set="SteelGalv", tile_w=100.0, metal_scale=1.0, tint=(0.78, 0.80, 0.82), macro=0.4, dirt=0.5, wear=0.5),
    "SteelWhite": dict(set="SteelPainted", tile_w=100.0, tint=(0.74, 0.75, 0.74), metal_scale=0.0, rough_bias=0.38, macro=0.4, dirt=0.9, wear=0.8),
    "SteelDark": dict(set="SteelDark", tile_w=100.0, tint=(1.55, 1.55, 1.60), metal_scale=0.5, rough_bias=0.10, macro=0.4, dirt=0.7, wear=0.8),
    "SteelRail": dict(set="SteelPainted", tile_w=100.0, tint=GOLD, metal_scale=0.0, rough_bias=0.35, macro=0.35, dirt=0.8, wear=1.0),
    "FasciaPaint": dict(set="SteelPainted", tile_w=100.0, tint=TEAL, metal_scale=0.0, rough_bias=0.36, macro=0.4, dirt=0.8, wear=0.8),
    "SignGold": dict(set="SteelPainted", tile_w=100.0, tint=GOLD, metal_scale=0.0, rough_bias=0.30, macro=0.3, dirt=0.4, wear=0.8),
    "Soffit": dict(set="SteelPainted", tile_w=100.0, tint=(0.80, 0.82, 0.82), metal_scale=0.0, rough_bias=0.45, macro=0.4, dirt=0.6, wear=0.3),
    "RoofSheet": dict(set="RoofSheet", tile_w=110.0, tint=(1.12, 1.14, 1.16), metal_scale=0.2, macro=0.6, dirt=1.0, wear=0.2, normal=1.0),
}

SEAT = dict(palette=(TEAL, GOLD, (0.78, 0.79, 0.76)), roughness=0.40, normal=0.8, dirt=0.5)
GLASS = dict(Glass=dict(tint=(0.30, 0.42, 0.48), opacity=0.22, roughness=0.03, specular=0.9),
             RoofLight=dict(tint=(0.85, 0.90, 0.95), opacity=0.55, roughness=0.35, specular=0.5))
ATLAS = dict(Hoarding=dict(texture="Hoardings", emissive=1.7, roughness=0.28, base=0.02),
             SignAtlas=dict(texture="Signage", emissive=0.0, roughness=0.5, base=1.0),
             Flag=dict(texture="Flags", emissive=0.0, roughness=0.75, base=1.0))
EMISSIVE = dict(LampFace=dict(color=(1.0, 0.97, 0.88), intensity=18.0, base=(0.0, 0.0, 0.0), roughness=0.2),
                ScorePanel=dict(color=(1.0, 1.0, 1.0), intensity=0.0, base=(0.010, 0.012, 0.016), roughness=0.18))
MARKING = dict(Marking=dict(color=(0.80, 0.80, 0.78), roughness=0.8),
               MarkingYellow=dict(color=(0.86, 0.66, 0.06), roughness=0.75))
FENCE = dict(ChainLink=dict(color=(0.55, 0.57, 0.58), roughness=0.45, metallic=0.9, tile_w=50.0))
PLAIN = dict(BinGreen=dict(color=(0.04, 0.13, 0.07), roughness=0.55, metallic=0.0))

ALL_SLOTS = (list(SURFACES) + ["Seat"] + list(GLASS) + list(ATLAS) + list(EMISSIVE) + list(MARKING) + list(FENCE) + list(PLAIN))
