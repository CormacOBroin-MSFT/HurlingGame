"""Atlas layout data shared by the texture generator (Pillow, venv) and the Blender mesh builders (no imports beyond config)."""

import BuildStadiumConfig as C

SIGN_CELL = 256
SIGN_COLS = 8
SIGNS = [f"BLOCK_{chr(ord('A') + i)}" for i in range(18)] + [f"NUM_{n}" for n in range(1, 17)] + [
    "EXIT", "STEWARD", "FIRST AID", "TOILETS", "PRESS", "TUNNEL", "TICKETS", "TURNSTILE", "NO SMOKING", "ASHFIELD PARK", "TEAM A", "TEAM B",
    "GATE A", "GATE B", "STAND", "CAUTION"]

FLAG_CELLS = 8  # flag designs side by side in one 4096 x 512 strip (3 club designs, 3 plain bicolour and 2 plain supporter flags)


def sign_uv(name):
    """(u0, u1, v0, v1) of a signage atlas cell; v is measured from the bottom like Blender/Unreal UVs."""
    i = SIGNS.index(name)
    col, row = i % SIGN_COLS, i // SIGN_COLS
    s = SIGN_COLS * SIGN_CELL
    inset = 2.0
    return ((col * SIGN_CELL + inset) / s, ((col + 1) * SIGN_CELL - inset) / s,
            1.0 - ((row + 1) * SIGN_CELL - inset) / s, 1.0 - (row * SIGN_CELL + inset) / s)
