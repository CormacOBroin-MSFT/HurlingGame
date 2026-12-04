"""Catalogue of crowd meshes: who they are, what they wear, how they pose, and the colour ranges the game may use for each.

Every entry becomes one static mesh ``SM_Spectator_<Name>`` and one record in ``crowd_palette.json``. ``weight`` is how common
the mesh is in a mixed crowd (relative), ``skin``/``hair`` are palette ranges (0..1 along the palette rows), ``county`` is the
probability that an instance wears county-colour pairs instead of everyday colours. ``kind`` selects where it belongs: seated
spectators fill seats, ``standing`` figures fill terraces and aisles. Original designs only: no real crest, club or sponsor.
"""

# body shape groups -> default skin / hair ranges (palette fractions)
FAIR = (0.00, 0.34)
FAIR_TAN = (0.04, 0.46)
MIXED = (0.20, 0.70)
DEEP = (0.62, 1.00)
HAIR_YOUNG = (0.00, 0.62)
HAIR_OLDER = (0.58, 0.92)
HAIR_DARK = (0.00, 0.30)
HAIR_CHILD = (0.08, 0.62)


def spec(name, body, pose, top, bottom, kind, weight, eye, skin, hair, county=0.15, **extra):
    d = dict(name=name, body=body, pose=pose, top=top, bottom=bottom, kind=kind, weight=weight, eye=eye, skin=skin,
             hair_range=hair, county=county)
    d.update(extra)
    return d


SPECTATORS = [
    # --- seated: adult men ------------------------------------------------------------------------------------------------
    spec("AdultMan_Relaxed_Puffer", "adult_man", "seated_relaxed", "puffer", "jeans", "seat", 1.0, 1, FAIR, HAIR_YOUNG, 0.12, hairstyle="short"),
    spec("AdultMan_Lean_Hoodie", "adult_man_heavy", "seated_lean", "hoodie", "jeans", "seat", 0.8, 0, FAIR_TAN, HAIR_YOUNG, 0.10, hairstyle="quiff", hat=None),
    spec("AdultMan_Crossed_Jersey", "adult_man", "seated_crossed", "jersey", "jeans", "seat", 0.9, 2, FAIR, HAIR_YOUNG, 1.0, hairstyle="crop"),
    spec("AdultMan_Clap_Parka", "adult_man_b", "seated_clap", "parka", "chinos", "seat", 0.5, 5, DEEP, HAIR_DARK, 0.15, hairstyle="crop"),
    spec("AdultMan_Relaxed_BaseCap", "adult_man_heavy", "seated_relaxed", "parka", "jeans", "seat", 0.7, 3, FAIR, HAIR_YOUNG, 0.12, hairstyle="short", hat="basecap"),
    spec("AdultMan_Cheer_Jersey", "adult_man", "seated_cheer", "jersey", "jeans", "seat", 0.5, 4, FAIR, HAIR_YOUNG, 1.0, hairstyle="short"),
    # --- seated: adult women ----------------------------------------------------------------------------------------------
    spec("AdultWoman_Relaxed_Parka", "adult_woman", "seated_relaxed", "parka", "jeans", "seat", 1.0, 2, FAIR, HAIR_YOUNG, 0.12, hairstyle="long", scarf=True),
    spec("AdultWoman_Lean_Puffer", "adult_woman_b", "seated_lean", "puffer", "jeans", "seat", 0.8, 5, MIXED, HAIR_DARK, 0.12, hairstyle="bob"),
    spec("AdultWoman_Crossed_Hoodie", "adult_woman", "seated_crossed", "hoodie", "jeans", "seat", 0.8, 3, FAIR, HAIR_YOUNG, 0.10, hairstyle="ponytail", hat="basecap"),
    spec("AdultWoman_Clap_Jersey", "adult_woman_b", "seated_clap", "jersey2", "jeans", "seat", 0.8, 0, FAIR_TAN, HAIR_YOUNG, 1.0, hairstyle="long"),
    spec("AdultWoman_Cheer_Puffer", "adult_woman", "seated_cheer", "puffer", "jeans", "seat", 0.5, 1, FAIR, HAIR_YOUNG, 0.2, hairstyle="ponytail"),
    # --- seated: older people -------------------------------------------------------------------------------------------------
    spec("OlderMan_Relaxed_Coat", "older_man", "seated_relaxed", "coat", "chinos", "seat", 0.9, 4, FAIR, HAIR_OLDER, 0.05, hairstyle="older", hat="flatcap", shoe="brogue"),
    spec("OlderMan_Crossed_Parka", "older_man", "seated_crossed", "parka", "chinos", "seat", 0.8, 6, FAIR, HAIR_OLDER, 0.10, hairstyle="older", glasses="square", shoe="brogue"),
    spec("OlderMan_Clap_Puffer", "older_man", "seated_clap", "puffer", "chinos", "seat", 0.5, 1, FAIR_TAN, HAIR_OLDER, 0.15, hairstyle="older", hat="beanie"),
    spec("OlderWoman_Relaxed_Coat", "older_woman", "seated_relaxed", "coat", "chinos", "seat", 0.9, 3, FAIR, HAIR_OLDER, 0.05, hairstyle="bob", scarf=True),
    spec("OlderWoman_Clap_Puffer", "older_woman", "seated_clap", "puffer", "jeans", "seat", 0.7, 2, FAIR, HAIR_OLDER, 0.15, hairstyle="bob", glasses="round", hat="beanie"),
    spec("OlderWoman_Crossed_Parka", "older_woman", "seated_crossed", "parka", "chinos", "seat", 0.6, 5, FAIR_TAN, HAIR_OLDER, 0.10, hairstyle="bob"),
    # --- seated: teenagers ---------------------------------------------------------------------------------------------------
    spec("Teen_Relaxed_Hoodie", "teen", "seated_relaxed", "hoodie", "track", "seat", 0.8, 6, FAIR, HAIR_YOUNG, 0.2, hairstyle="short", hat="basecap", backwards=True),
    spec("Teen_Lean_Jersey", "teen", "seated_lean", "jersey", "track", "seat", 0.7, 0, FAIR, HAIR_YOUNG, 1.0, hairstyle="quiff"),
    spec("Teen_Clap_Puffer", "teen", "seated_clap", "puffer", "jeans", "seat", 0.6, 7, MIXED, HAIR_YOUNG, 0.2, hairstyle="curly"),
    spec("Teen_Cheer_Jersey", "teen", "seated_cheer", "jersey2", "jeans", "seat", 0.5, 1, FAIR, HAIR_YOUNG, 1.0, hairstyle="short"),
    # --- seated: children -------------------------------------------------------------------------------------------------------
    spec("Child_Relaxed_Puffer", "child", "seated_relaxed", "puffer", "jeans", "seat", 0.7, 7, FAIR, HAIR_CHILD, 0.25, hairstyle="child_long", hat="beanie", pompom=True),
    spec("Child_Clap_Jersey", "child", "seated_clap", "jersey", "jeans", "seat", 0.8, 2, FAIR, HAIR_CHILD, 1.0, hairstyle="child_short"),
    spec("Child_Cheer_Hoodie", "child", "seated_cheer", "hoodie", "jeans", "seat", 0.6, 3, FAIR_TAN, HAIR_CHILD, 0.3, hairstyle="child_long"),
    spec("Child_Lean_Parka", "child", "seated_lean", "parka", "jeans", "seat", 0.5, 4, FAIR, HAIR_CHILD, 0.2, hairstyle="child_short", hat="basecap"),
    # --- standing / cheering (terraces, aisles, standing areas, celebrations) ---------------------------------------------------
    spec("AdultMan_ArmsUp_Jersey", "adult_man", "stand_arms_up", "jersey", "jeans", "standing", 1.0, 1, FAIR, HAIR_YOUNG, 1.0, hairstyle="short"),
    spec("AdultMan_FistPump_Puffer", "adult_man_heavy", "stand_fist_pump", "puffer", "jeans", "standing", 0.8, 0, FAIR_TAN, HAIR_YOUNG, 0.2, hairstyle="crop"),
    spec("AdultWoman_ArmsUp_Parka", "adult_woman", "stand_arms_up", "parka", "jeans", "standing", 0.8, 5, FAIR, HAIR_YOUNG, 0.2, hairstyle="long"),
    spec("AdultWoman_Clap_Hoodie", "adult_woman_b", "stand_clap", "hoodie", "jeans", "standing", 0.6, 2, MIXED, HAIR_DARK, 0.2, hairstyle="ponytail"),
    spec("OlderMan_Stand_Coat", "older_man", "stand_relaxed", "coat", "chinos", "standing", 0.6, 3, FAIR, HAIR_OLDER, 0.05, hairstyle="older", hat="flatcap", shoe="brogue"),
    spec("Teen_ArmsUp_Hoodie", "teen", "stand_arms_up", "hoodie", "track", "standing", 0.7, 6, FAIR, HAIR_YOUNG, 0.3, hairstyle="quiff"),
    spec("Child_ArmsUp_Jersey", "child", "stand_arms_up", "jersey2", "jeans", "standing", 0.6, 7, FAIR, HAIR_CHILD, 1.0, hairstyle="child_short"),
    spec("AdultMan_Clap_Tee", "adult_man_b", "stand_clap", "tee", "jeans", "standing", 0.4, 6, DEEP, HAIR_DARK, 0.4, hairstyle="crop"),
]


def by_name(name):
    for item in SPECTATORS:
        if item["name"] == name:
            return item
    raise KeyError(name)


SKIN_NAMES = {FAIR: "Fair", FAIR_TAN: "Tan", MIXED: "Mixed", DEEP: "Deep"}
HAIR_NAMES = {HAIR_YOUNG: "Young", HAIR_OLDER: "Older", HAIR_DARK: "Dark", HAIR_CHILD: "Child"}


def mesh_name(item):
    return f"SM_Spectator_{item['name']}"


def instance_name(item):
    """Material instance shared by every mesh with the same skin range, hair range and county-colour probability."""
    return f"MI_Spectator_{SKIN_NAMES[item['skin']]}_{HAIR_NAMES[item['hair_range']]}_C{int(round(item['county'] * 100)):02d}"
