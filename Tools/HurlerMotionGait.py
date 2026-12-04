"""Locomotion generators: walk / jog / run / sprint cycles, idles and the guard (jockey) set.

Gait model (all in-place on a treadmill: ground points move opposite to the travel direction at the advertised speed,
so a planted sole point never slides):

* stance: the foot rolls heel -> flat -> ball about points that stay fixed on the ground (pitch profile per gait; the
  ball pivot is the metatarsal joint so the flat toes never move while the heel lifts);
* swing: the hip-to-ankle "virtual leg" (angle along the travel direction, length) follows a spline through knee/hip
  keys, with position and velocity matched to the stance at toe-off and touchdown; a clearance guard lifts the sole;
* pelvis: spring-mass dip in stance and a ballistic arc in flight (running) or a double bump (walking); its base height
  keeps the stance legs at least ``k_td``/``k_to`` degrees flexed; plus sway, drop and counter-rotation;
* trunk lean, arm swing (rest-relative rigid arm rotation) and head stabilisation per gait.
"""

import math

import numpy as np

import HurlerMotionLib as lib
import HurlerMotionClip as mc
from HurlerMotionLib import FPS, GRAVITY, euler, hermite_eval, pchip_tangents, rx, rz, unit


def pchip_fn(keys):
    tk = np.array([k[0] for k in keys], float)
    yk = np.array([[k[1]] for k in keys], float)
    mk = pchip_tangents(tk, yk)
    return lambda x: hermite_eval(tk, yk, mk, np.atleast_1d(np.asarray(x, float)))[:, 0]


# sliotar carried in the left hand at belly height (chest-space rest coordinates), palm up, fingers forward
CARRY_BALL = (np.array([9.0, -29.0, 117.0]), unit([0.12, 0.10, 1.0]), unit([-0.18, -1.0, 0.08]))
CARRY_FINGERS = (0.55, 0.5, 0.5, 0.5, 0.5)

GAITS = {
    "Walk": dict(
        speed=150, N=62, duty=0.62, td_frac=0.36, step_w=8.5, toe_out=7.0, k_td=5.0, k_to=14.0, bob=2.2, dip_scale=1.0,
        pitch_keys=[(0, 20), (0.11, 0), (0.45, 0), (0.72, -18), (1.0, -50)],
        swing_keys=[(0.30, -2, 62), (0.56, 12, 46), (0.80, 27, 18)],
        swing_pitch=[(0.35, -36), (0.65, -6), (0.88, 8)], swing_toe=[(0.3, 18), (0.6, 4)],
        sw_bump=1.5, sway=2.2, roll=3.0, yaw=4.0, chest=5.5, lean=2.5, head_pitch=0.0, head_follow=0.35,
        arm=dict(c=2, A=13, abd=-34, e0=-24, e1=7, lag=0.05),
        harm=dict(c=6, A=6, abd=-32, e0=-8, e1=3, rot=0, flex_base=6, tilt=18),
    ),
    "Jog": dict(
        speed=320, N=44, duty=0.34, td_frac=0.38, step_w=7.5, toe_out=5.0, k_td=10.0, bob=0, dip_scale=1.15,
        pitch_keys=[(0, 12), (0.10, 0), (0.42, 0), (0.70, -22), (1.0, -52)],
        swing_keys=[(0.16, -10, 64), (0.38, 8, 94), (0.64, 38, 82), (0.84, 46, 44)],
        swing_pitch=[(0.30, -38), (0.60, -14), (0.86, 4)], swing_toe=[(0.3, 15), (0.6, 4)],
        sw_bump=1.0, sway=1.8, roll=3.5, yaw=5.0, chest=6.5, lean=8.0, head_pitch=2.0, head_follow=0.3,
        arm=dict(c=6, A=28, abd=-30, e0=34, e1=10, lag=0.04),
        harm=dict(c=10, A=10, abd=-30, e0=0, e1=4, rot=0, flex_base=8, tilt=22),
    ),
    "Run": dict(
        speed=560, N=40, duty=0.26, td_frac=0.36, step_w=6.5, toe_out=4.0, k_td=12.0, bob=0, dip_scale=1.1,
        pitch_keys=[(0, 6), (0.10, 0), (0.40, 0), (0.70, -24), (1.0, -52)],
        swing_keys=[(0.15, -14, 72), (0.36, 6, 108), (0.62, 42, 90), (0.82, 56, 50)],
        swing_pitch=[(0.28, -40), (0.56, -18), (0.86, 2)], swing_toe=[(0.3, 15), (0.6, 4)],
        sw_bump=0.5, sway=1.4, roll=3.0, yaw=6.0, chest=8.0, lean=14.0, head_pitch=3.0, head_follow=0.25,
        arm=dict(c=8, A=42, abd=-30, e0=44, e1=12, lag=0.04),
        harm=dict(c=12, A=14, abd=-30, e0=4, e1=5, rot=0, flex_base=10, tilt=25),
    ),
    "Sprint": dict(
        speed=770, N=30, duty=0.22, td_frac=0.34, step_w=5.5, toe_out=3.0, k_td=14.0, bob=0, dip_scale=1.0,
        pitch_keys=[(0, -10), (0.30, -8), (0.62, -24), (1.0, -54)],
        swing_keys=[(0.14, -16, 78), (0.34, 4, 124), (0.60, 52, 98), (0.80, 66, 52)],
        swing_pitch=[(0.26, -42), (0.55, -22), (0.86, -6)], swing_toe=[(0.3, 12), (0.6, 4)],
        sw_bump=0.0, sway=1.0, roll=2.5, yaw=7.0, chest=9.0, lean=22.0, head_pitch=-2.0, head_follow=0.2,
        arm=dict(c=10, A=52, abd=-32, e0=46, e1=14, lag=0.03),
        harm=dict(c=14, A=18, abd=-30, e0=8, e1=6, rot=0, flex_base=12, tilt=25),
    ),
}


class Leg:
    def __init__(self, model, spec, side):
        self.m, self.spec, self.side = model, spec, side
        self.sgn = 1.0 if side == "l" else -1.0
        self.N = spec["N"]
        self.T = self.N / FPS
        self.Tst = spec["duty"] * self.T
        self.v = float(spec["speed"])
        self.f0 = 0 if side == "l" else self.N // 2
        d = unit(np.array(spec.get("dir", (0.0, -1.0)), float))
        self.d = np.array([d[0], d[1], 0.0])
        self.perp = np.array([1.0, 0.0, 0.0]) if abs(d[1]) >= abs(d[0]) else np.array([0.0, 1.0, 0.0])
        off = spec.get("off", (spec["step_w"], -spec["step_w"]))
        self.off = off[0] if side == "l" else off[1]
        along0 = spec["td_frac"] * self.v * self.Tst
        self.flat0 = self.d * along0 + self.perp * self.off + np.array([0.0, 0.0, model.ankle_z])
        self.yaw = self.sgn * spec["toe_out"]
        self.Rz = rz(self.yaw)
        mirror = np.array([self.sgn, 1.0, 1.0])
        self.heel = model.foot_pts["heel"] * mirror
        # ball pivot = the metatarsal joint itself, so the flat toes never move while the heel lifts
        ix = model.idx
        self.ball = (model.head0[ix["ball_l"]] - model.head0[ix["foot_l"]]) * mirror
        self.pitch_fn = pchip_fn(spec["pitch_keys"])
        self.swing = None
        self.clear = spec.get("clear", 1.6)
        self.sole_rel = [model.foot_pts[k] * mirror for k in ("heel", "ball", "toe")]

    def stance(self, tl):
        s = min(max(tl / self.Tst, 0.0), 1.0)
        p = float(self.pitch_fn(s)[0])
        flat = self.flat0 - self.d * (self.v * tl)
        rel = self.heel if p >= 0 else self.ball
        piv = flat + self.Rz @ rel
        ankle = piv - self.Rz @ rx(-p) @ rel
        return ankle, p, max(0.0, -p)

    def build_swing(self, pelvis):
        m, spec, side = self.m, self.spec, self.side
        t0 = self.f0 / FPS

        def hip(t):
            pos, rot = pelvis(t)
            return m.hip_pos(side, pos, rot)

        eps = 1.0 / (FPS * 30)
        t_to, t_td = t0 + self.Tst, t0 + self.T
        a_to, p_to, tb_to = self.stance(self.Tst)
        a_to2, p_to2, _ = self.stance(self.Tst - eps)
        a_td, p_td, tb_td = self.stance(0.0)
        a_td2, p_td2, _ = self.stance(eps)
        d = self.d

        def polar(a, t):
            v = a - hip(t)
            fwd = float(v @ d)
            return np.array([math.degrees(math.atan2(fwd, -v[2])), math.hypot(fwd, v[2])])

        P_to, P_to2 = polar(a_to, t_to), polar(a_to2, t_to - eps)
        P_td, P_td2 = polar(a_td, t_td), polar(a_td2, t_td + eps)
        m_to, m_td = (P_to - P_to2) / eps, (P_td2 - P_td) / eps
        m_to[1] = min(m_to[1], 0.0)          # never lengthen the leg past full extension after toe-off
        Tsw = self.T - self.Tst
        if "polar_keys" in spec:
            keys = spec["polar_keys"]
            mid = [np.array([k[1], k[2]], float) for k in keys]
        else:
            keys = spec["swing_keys"]
            mid = [self._hk(h, k) for _, h, k in keys]
        tk = np.array([0.0] + [k[0] * Tsw for k in keys] + [Tsw])
        yk = np.array([P_to] + mid + [P_td])
        mk = pchip_tangents(tk, yk)
        mk[0], mk[-1] = m_to, m_td
        pk = spec["swing_pitch"]
        tp = np.array([0.0] + [k[0] * Tsw for k in pk] + [Tsw])
        yp = np.array([[p_to]] + [[k[1]] for k in pk] + [[p_td]])
        mp = pchip_tangents(tp, yp)
        mp[0], mp[-1] = (p_to - p_to2) / eps, (p_td2 - p_td) / eps
        tt = spec["swing_toe"]
        tq = np.array([0.0] + [k[0] * Tsw for k in tt] + [Tsw])
        yq = np.array([[tb_to]] + [[k[1]] for k in tt] + [[tb_td]])
        mq = pchip_tangents(tq, yq)
        mq[0], mq[-1] = 0.0, 0.0
        self.swing = dict(tk=tk, yk=yk, mk=mk, tp=tp, yp=yp, mp=mp, tq=tq, yq=yq, mq=mq, Tsw=Tsw, hip=hip, t0=t0)

    def _hk(self, H, K):
        m = self.m
        h, k = math.radians(H), math.radians(K)
        tuck = self.spec.get("tuck", -1)      # -1: shank trails opposite to the travel direction (forward gaits)
        knee = m.l_thigh * np.array([math.sin(h), -math.cos(h)])
        ank = knee + m.l_calf * np.array([math.sin(h + tuck * k), -math.cos(h + tuck * k)])
        return np.array([math.degrees(math.atan2(ank[0], -ank[1])), float(np.hypot(*ank))])

    def foot(self, f):
        """Ankle target and foot angles at frame ``f`` (0..N)."""
        tl_f = (f - self.f0) % self.N
        tl = tl_f / FPS
        if tl <= self.Tst + 1e-9:
            a, p, tb = self.stance(tl)
            return np.array([a[0], a[1], a[2], self.yaw, p, 0.0, tb])
        sw = self.swing
        ts = np.array([tl - self.Tst])
        theta_r = hermite_eval(sw["tk"], sw["yk"], sw["mk"], ts)[0]
        p = hermite_eval(sw["tp"], sw["yp"], sw["mp"], ts)[0, 0]
        tb = hermite_eval(sw["tq"], sw["yq"], sw["mq"], ts)[0, 0]
        hip = sw["hip"](f / FPS)
        th = math.radians(theta_r[0])
        u = (tl - self.Tst) / sw["Tsw"]
        along = float(hip @ self.d) + theta_r[1] * math.sin(th)
        cross = self.off + math.copysign(1.0, self.off) * self.spec["sw_bump"] * math.sin(math.pi * u)
        ankle = self.d * along + self.perp * cross
        ankle[2] = hip[2] - theta_r[1] * math.cos(th)
        # toe/heel clearance guard (faded out at both ends so toe-off and touchdown stay exact)
        dm = rz(self.yaw) @ rx(-p)
        dt = rz(self.yaw) @ rx(-(p + max(tb, 0.0)))
        pts = [dm @ self.sole_rel[0], dm @ self.sole_rel[1], dm @ self.ball + dt @ (self.sole_rel[2] - self.ball)]
        low = min(pt[2] for pt in pts)
        deficit = self.clear - (ankle[2] + low)
        if deficit > 0:
            fade = max(0.0, min(1.0, u / 0.12, (1 - u) / 0.12))
            ankle[2] += deficit * fade * fade * (3 - 2 * fade)
        return np.array([ankle[0], ankle[1], ankle[2], self.yaw, p, 0.0, max(tb, 0.0)])


def gait_clip(model, solver, name, spec, carry, family="locomotion", arms=None):
    N = spec["N"]
    T = N / FPS
    D, v = spec["duty"], spec["speed"]
    Tst = D * T
    walk = D > 0.5
    tf = T / 2 - Tst
    v0 = GRAVITY * tf / 2
    dc = GRAVITY * tf * Tst / (2 * math.pi) * spec.get("dip_scale", 1.0) if not walk else 0.0

    def zprof(t):
        ph = (t % T) / T
        if walk:
            return 0.5 * spec["bob"] * (1 + math.cos(4 * math.pi * (ph - D / 2)))
        s = t % (T / 2)
        if s < Tst:
            return -dc * math.sin(math.pi * s / Tst)
        tau = s - Tst
        return v0 * tau - 0.5 * GRAVITY * tau * tau

    lean_p, lean_s = 0.4 * spec["lean"], 0.6 * spec["lean"]
    extra_roll = spec.get("pelvis_roll0", 0.0)

    def rot(t):
        ph = (t % T) / T
        return (lean_p, -spec["roll"] * math.cos(2 * math.pi * (ph - D / 2)) + extra_roll,
                -spec["yaw"] * math.cos(2 * math.pi * ph))

    def sway(t):
        return spec["sway"] * math.cos(2 * math.pi * ((t % T) / T - D / 2))

    legs = {s: Leg(model, spec, s) for s in "lr"}
    l1, l2 = model.l_thigh, model.l_calf

    def dmax_for(k):
        return math.sqrt(l1 * l1 + l2 * l2 + 2 * l1 * l2 * math.cos(math.radians(k)))

    base = 1e9
    for side, leg in legs.items():
        for k in range(0, int(math.ceil(leg.Tst * FPS * 4)) + 1):
            tl = min(k / (FPS * 4), leg.Tst)
            t_abs = leg.f0 / FPS + tl
            a, _, _ = leg.stance(tl)
            s = tl / leg.Tst
            ramp = min(max((s - 0.45) / 0.55, 0.0), 1.0)
            kmin = spec["k_td"] + (spec.get("k_to", spec["k_td"] + 8.0) - spec["k_td"]) * ramp * ramp * (3 - 2 * ramp)
            dmax = dmax_for(kmin)
            hip0 = model.hip_pos(side, (sway(t_abs), 0.0, 0.0), rot(t_abs))
            dh = math.hypot(a[0] - hip0[0], a[1] - hip0[1])
            allowed = a[2] + math.sqrt(max(dmax * dmax - dh * dh, 0.0)) - hip0[2]
            base = min(base, allowed - zprof(t_abs))

    def pelvis(t):
        return (np.array([sway(t), 0.0, base + zprof(t)]), rot(t))

    for leg in legs.values():
        leg.build_swing(pelvis)

    frames = np.arange(N + 1)
    pel = np.array([pelvis(f / FPS)[0] for f in frames])
    pel_r = np.array([pelvis(f / FPS)[1] for f in frames])
    lf = np.array([legs["l"].foot(int(f)) for f in frames])
    rf = np.array([legs["r"].foot(int(f)) for f in frames])
    ph = frames / N
    c2 = np.cos(2 * np.pi * ph)
    chest_world = spec["chest"] * c2
    spine = np.stack([np.full(N + 1, lean_s), -0.55 * pel_r[:, 1] + spec.get("spine_roll0", 0.0),
                      (spec["yaw"] + spec["chest"]) * c2 + spec.get("spine_yaw0", 0.0)], axis=1)
    head = np.stack([np.full(N + 1, spec["head_pitch"]), -0.5 * (pel_r[:, 1] + spine[:, 1]),
                     spec["head_follow"] * chest_world + spec.get("head_yaw0", 0.0)], axis=1)
    clip = mc.Clip(name, N, family, loop=True, speed=v, carry=carry, direction=spec.get("dir", (0.0, -1.0)))
    clip.base(pelvis=pel, pelvis_r=pel_r, spine=spine, head=head, lf=lf, rf=rf)
    if arms is not None:
        arms(clip, model, ph, frames, carry)
    else:
        default_arms(clip, model, spec, ph, frames, carry)
    clip.event("FootPlant_L", 0.0).event("FootPlant_R", T / 2)
    clip.event("FootLift_L", Tst % T).event("FootLift_R", (T / 2 + Tst) % T)
    clip.meta.update(gait=dict(duty=D, stance_s=Tst, flight_s=max(0.0, tf), step_cm=v * T / 2, stride_cm=v * T,
                               cadence_steps_s=2 / T, base_pelvis_dz=float(base)))
    return clip


def time_reverse(clip, shift_frames):
    """Play a loop backwards (re-phased so the left foot touches down at frame 0): the same foot paths traversed in
    reverse, which is exactly a locomotion loop in the opposite direction with no sliding."""
    n = clip.n
    idx = [(shift_frames - f) % n for f in range(n + 1)]
    idx[n] = idx[0]
    for key in list(clip.arrays):
        clip.arrays[key] = clip.arrays[key][idx]
    for which, (pos, v1, v2, space) in list(clip.hand_arrays.items()):
        clip.hand_arrays[which] = (pos[idx], v1[idx], v2[idx], space)
    clip.dir = -clip.dir
    return clip


def default_arms(clip, model, spec, ph, frames, carry):
    N = clip.n
    a, h = spec["arm"], spec["harm"]
    lag = a["lag"]
    swing = -np.cos(2 * np.pi * (ph - lag))                       # left arm: forward when the right leg is forward
    hp, hv1, hv2 = [], [], []
    for f in frames:
        sr = np.cos(2 * np.pi * (ph[f] - lag))
        p, d1, d2 = model.hurley_carry(flex=h["flex_base"] + h["A"] * sr, abd=h["abd"], rot=h.get("rot", 0),
                                       elb=h["e0"] + h["e1"] * sr, tilt=h.get("tilt", 0), across=h.get("across", 0))
        hp.append(p)
        hv1.append(d1)
        hv2.append(d2)
    clip.hand_frames("rh", np.array(hp), np.array(hv1), np.array(hv2), "chest")
    if carry:
        carry_left(clip, N)
    else:
        larm = np.stack([a["c"] + a["A"] * swing, np.full(N + 1, a["abd"]), np.zeros(N + 1),
                         a["e0"] + a["e1"] * swing], axis=1)
        clip.base(larm=larm)


def carry_left(clip, N, pos=None):
    p, n, af = CARRY_BALL
    if pos is not None:
        p = pos
    clip.hand_frames("lh", np.tile(p, (N + 1, 1)), np.tile(n, (N + 1, 1)), np.tile(af, (N + 1, 1)), "chest")
    clip.base(lh_ik=np.ones(N + 1), fing_l_style=np.ones(N + 1), fing_l=np.tile(CARRY_FINGERS, (N + 1, 1)))


def build_gait_clips(model, solver, names=None):
    out = []
    for gait, spec in GAITS.items():
        for carry in (False, True):
            name = f"{gait}_{'Carry' if carry else 'Free'}"
            if names and name not in names:
                continue
            out.append(gait_clip(model, solver, name, spec, carry))
    return out
