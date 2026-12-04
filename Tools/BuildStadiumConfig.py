"""Shared dimensions, colours and conventions for the Ashfield stadium build (centimetres, Blender world axes).

Blender axes: +X toward the right goal, -Y is the near (broadcast) touchline, +Y the far touchline, +Z up.  Unreal
imports Blender (x, y, z) as (x, -y, z), so every JSON file written for the game negates y (see ``ue()``).
"""

import math

# ---- pitch (fixed by the game) -------------------------------------------------------------------------------------
GOAL_X = 7250.0
TOUCH_Y = 4250.0
RUNOFF = 500.0
BALLSTOP_X = 7875.0  # ball-stop poles (built by another agent)

# ---- perimeter: grass edge -> kerb -> tarmac band -> hoardings -> stewards' walk -> stand front wall -------------------
KERB_Y0, KERB_Y1 = 4750.0, 4790.0        # long sides (mowing edge, 5.0 m run-off)
KERB_X0, KERB_X1 = 7950.0, 7990.0        # ends (ball-stop net stands at 7,875)
HOARD_Y = 5090.0                          # hoarding face on the long sides
HOARD_X = 8200.0                          # hoarding face at the ends
HOARD_H = 100.0                           # board height
HOARD_LEN = 320.0                         # board unit length
HOARD_DEPTH = 14.0
HOARD_RAISE = 12.0                        # clear gap under the board
WALK_Z = 1.0                              # tarmac top
KERB_Z = 1.4

# ---- far main stand (+Y) -------------------------------------------------------------------------------------------
FAR_X0, FAR_X1 = -7250.0, 7250.0
FAR_FRONT_Y = 5450.0
FAR_ROWS = 15
GOING = 80.0
TREAD0_Z = 80.0
SEAT_PITCH = 50.0
SEAT_W = 45.0
BLOCK_SEATS = 14
AISLE_W = 100.0
MODULE_W = BLOCK_SEATS * SEAT_PITCH + AISLE_W    # 800
FAR_BLOCKS = 18
SEAT_H = 45.0                                    # seat surface above the tread
SEAT_BACK_H = 80.0                               # top of backrest above the tread

# ---- near terrace (-Y) ---------------------------------------------------------------------------------------------
NEAR_FRONT_Y = -5450.0
NEAR_STEPS = 8
NEAR_RISE = 17.0
NEAR_GOING = 45.0

# ---- end terraces (+X, mirrored by the game for -X) ----------------------------------------------------------------
END_FRONT_X = 8500.0
END_STEPS = 22
END_RISE = 16.0
END_GOING = 60.0
END_HALF_Y = 5450.0

# ---- floodlights ---------------------------------------------------------------------------------------------------
FLOOD_POS = [(9400.0, 6600.0), (-9400.0, 6600.0), (9400.0, -6600.0), (-9400.0, -6600.0)]  # Blender x, y
FLOOD_H = 3600.0

# ---- club identity (original, fictional) ---------------------------------------------------------------------------
CLUB = "ASHFIELD"
GROUND = "ASHFIELD PARK"
TEAL = (0.0, 0.30, 0.32)
GOLD = (0.95, 0.66, 0.08)
WHITE = (0.82, 0.83, 0.80)

# seat colour pattern map: one texel per seat (256 x 16); the last texels are reserved palette swatches
PATTERN_W, PATTERN_H = 256, 16
PATTERN_SWATCH_COL = 252   # +0 primary, +1 secondary, +2 tertiary

# hoarding design atlas (4096 x 4096): 4 columns x 12 rows of 1024 x 320 cells, one board design per cell
ATLAS_SIZE = 4096
ATLAS_COLS, ATLAS_ROWS = 4, 12
ATLAS_CELL = (1024, 320)
HOARD_DESIGNS = 48


def ue(point):
    """Blender (x, y, z) -> Unreal (x, -y, z)."""
    return [round(float(point[0]), 2), round(-float(point[1]), 2), round(float(point[2]), 2)]


def ue_yaw(yaw_blender_deg):
    """A Blender yaw (CCW about +Z seen from above) becomes the negated yaw in Unreal's mirrored y."""
    return round(-float(yaw_blender_deg), 3)


# ---- row geometry for the far stand --------------------------------------------------------------------------------
def tread_heights(rows=FAR_ROWS, going=GOING, z0=TREAD0_Z, focus_y=TOUCH_Y, front_y=FAR_FRONT_Y, eye=120.0, c=9.0):
    """Tread surface height for each row from a C-value sightline to the touchline (cm), rounded to 0.5 cm."""
    z = [z0]
    for r in range(1, rows):
        d_here = (front_y + going * r) - focus_y
        d_front = d_here - going
        eye_front = z[-1] + eye
        eye_here = (eye_front + c) * d_here / d_front
        rise = min(max(eye_here - eye - z[-1], 20.0), 30.0)
        z.append(z[-1] + round(rise * 2) / 2.0)
    return z


def seat_centre_x(block, i):
    """x of seat *i* (0-based) in block *block* of the far stand; aisles sit between blocks and at both ends."""
    return FAR_X0 + AISLE_W + block * MODULE_W + SEAT_PITCH * (i + 0.5)
