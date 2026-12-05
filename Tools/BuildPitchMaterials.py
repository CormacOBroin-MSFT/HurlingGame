"""HLSL for the PitchKit materials, generated from the shared pitch constants (pure Python, no Unreal import).

The turf master material is one Custom HLSL node fed by ordinary material parameters, so every look control stays an
overridable parameter on material instances. The same constants (``BuildPitchCommon.pitch_lines``) drive the numpy
mirror used to verify the markings, so the shader geometry cannot drift from the C++ pitch.
"""

import BuildPitchCommon as C

# (parameter / HLSL input name, default, group)
TURF_SCALARS = [
    ("StripeWidth", 725.0, "Mowing"), ("StripeContrast", 0.9, "Mowing"), ("StripeMode", 0.0, "Mowing"),
    ("StripeWobble", 1.0, "Mowing"), ("StripeLean", 0.14, "Mowing"), ("BorderWidth", 300.0, "Mowing"),
    ("Sheen", 0.35, "Mowing"),
    ("WearAmount", 1.0, "Wear"), ("Dryness", 0.25, "Wear"), ("Patchiness", 1.0, "Wear"), ("ScuffAmount", 1.0, "Wear"),
    ("Wetness", 0.0, "Wear"),
    ("PaintEnabled", 1.0, "Paint"), ("PaintWidth", 10.0, "Paint"), ("PaintWear", 0.5, "Paint"),
    ("NormalStrength", 1.0, "Surface"), ("RoughnessScale", 1.0, "Surface"), ("AOStrength", 1.0, "Surface"),
    ("GrassTileCm", 170.0, "Surface"), ("SoilTileCm", 300.0, "Surface"),
]
TURF_VECTORS = [
    ("GrassTint", (1.0, 1.0, 1.0), "Colour"), ("SoilTint", (1.0, 1.0, 1.0), "Colour"),
    ("PaintColor", (0.74, 0.76, 0.70), "Paint"),
]
# HLSL input name -> (parameter name, texture asset, sampler kind)
TURF_TEXTURES = [
    ("TexGrassBC", "GrassBC", "T_PitchGrass_BC", "color"), ("TexGrassN", "GrassN", "T_PitchGrass_N", "normal"),
    ("TexGrassORH", "GrassORH", "T_PitchGrass_ORH", "masks"),
    ("TexSoilBC", "SoilBC", "T_PitchSoil_BC", "color"), ("TexSoilN", "SoilN", "T_PitchSoil_N", "normal"),
    ("TexSoilORH", "SoilORH", "T_PitchSoil_ORH", "masks"),
    ("TexMacro", "Macro", "T_PitchMacro_M", "masks"), ("TexVar", "Variation", "T_PitchVariation_M", "masks"),
]


def _f(value):
    return f"{value:.6f}"


def _vec3(values):
    return "float3(" + ", ".join(_f(v) for v in values) + ")"


def _hex_layer(prefix, texture, tile, mean_bc, mean_orh):
    """Hex-grid stochastic tiling (Mikkelsen) with variance-preserving blending of colour, normal and ORH."""
    code = """
float3 @P@BC = 0; float2 @P@N = 0; float3 @P@ORH = 0;
{
    float2 st = P / @TILE@;
    float2 dsx = dPdx / @TILE@;
    float2 dsy = dPdy / @TILE@;
    float2 hs = st * 3.46410162;
    float2 sk = float2(hs.x, hs.y * 1.15470054 - hs.x * 0.57735027);
    float2 idb = floor(sk);
    float3 tp = float3(frac(sk), 0.0);
    tp.z = 1.0 - tp.x - tp.y;
    float sg = step(0.0, -tp.z);
    float sd = 2.0 * sg - 1.0;
    float3 w = float3(-tp.z * sd, sg - tp.y * sd, sg - tp.x * sd);
    w = pow(max(w, 0.0001), 3.0);
    w = w / (w.x + w.y + w.z);
    float2 vx[3];
    vx[0] = idb + float2(sg, sg);
    vx[1] = idb + float2(sg, 1.0 - sg);
    vx[2] = idb + float2(1.0 - sg, sg);
    float3 accB = 0; float2 accN = 0; float3 accO = 0; float wsq = 0;
    [unroll]
    for (int k = 0; k < 3; k++)
    {
        float2 v = vx[k];
        float2 cen = float2(v.x + 0.5 * v.y, v.y / 1.15470054) / 3.46410162;
        float ang = abs(v.x * v.y) + abs(v.x + v.y) + 3.14159265;
        ang = fmod(ang, 6.2831853);
        if (ang > 3.14159265) ang -= 6.2831853;
        float cs = cos(ang); float sn = sin(ang);
        float2x2 rot = float2x2(cs, -sn, sn, cs);
        float2 ofs = float2(frac(sin(dot(v, float2(127.1, 311.7))) * 43758.5453),
                            frac(sin(dot(v, float2(269.5, 183.3))) * 43758.5453));
        float2 uvk = mul(st - cen, rot) + cen + ofs;
        float2 gx = mul(dsx, rot);
        float2 gy = mul(dsy, rot);
        float wk = (k == 0) ? w.x : ((k == 1) ? w.y : w.z);
        float3 b = @TEX@BC.SampleGrad(@TEX@BCSampler, uvk, gx, gy).rgb;
        float2 n = @TEX@N.SampleGrad(@TEX@NSampler, uvk, gx, gy).rg * 2.0 - 1.0;
        n = mul(rot, n);
        float3 o = @TEX@ORH.SampleGrad(@TEX@ORHSampler, uvk, gx, gy).rgb;
        accB += wk * (b - MEANBC);
        accN += wk * n;
        accO += wk * (o - MEANORH);
        wsq += wk * wk;
    }
    float inv = rsqrt(wsq);
    @P@BC = max(MEANBC + accB * inv, 0.002);
    @P@N = accN * inv;
    @P@ORH = saturate(MEANORH + accO * inv);
}
"""
    return (code.replace("@TEX@", texture).replace("@P@", prefix).replace("@TILE@", tile).replace("MEANBC", _vec3(mean_bc))
            .replace("MEANORH", _vec3(mean_orh)))


def _paint_lines():
    """Unrolled marking coverage; ``pw`` is the (wobbled) pitch position, ``fpx`` the pixel footprint in cm."""
    lines = [
        "float2 pa = abs(pw);",
        "float2 sgn = float2(pw.x < 0.0 ? -1.0 : 1.0, pw.y < 0.0 ? -1.0 : 1.0);",
        "float hw = max(PaintWidth, 1.0) * 0.5;",
        "float cover = 0.0;",
    ]
    for axis, c, a0, a1 in C.pitch_lines():
        across, along = ("pa.x", "pa.y") if axis == 0 else ("pa.y", "pa.x")
        fp_across, fp_along = ("fpx.x", "fpx.y") if axis == 0 else ("fpx.y", "fpx.x")
        lines.append(f"""{{
    float t = abs({across} - {_f(c)});
    float fp = max({fp_across}, 0.02);
    float s = saturate((min(t + 0.5 * fp, hw) - max(t - 0.5 * fp, -hw)) / fp);
    float fa = max({fp_along}, 0.02);
    float beyond = max({_f(a0)} - {along}, {along} - {_f(a1)});
    cover = max(cover, s * saturate(0.5 - beyond / fa));
}}""")
    lines.append(f"""{{
    float2 q = float2(pa.x - {_f(C.ARC_CENTRE_X)}, pa.y);
    float rr = length(q);
    float t = abs(rr - {_f(C.PENALTY_ARC_RADIUS)});
    float2 nr = q / max(rr, 0.001);
    float fp = max(abs(dot(dPdx * sgn, nr)) + abs(dot(dPdy * sgn, nr)), 0.02);
    float s = saturate((min(t + 0.5 * fp, hw) - max(t - 0.5 * fp, -hw)) / fp);
    cover = max(cover, s * saturate(0.5 - q.x / fp));
}}""")
    lines.append(f"""{{
    const uint glyphs[10] = {{63, 6, 91, 79, 102, 109, 125, 7, 127, 111}};
    const int labels[4] = {{13, 20, 45, 65}};
    const float2 centres[7] = {{float2(0,37), float2(22,18), float2(22,-18), float2(0,-37),
                               float2(-22,-18), float2(-22,18), float2(0,0)}};
    float yy = {_f(C.TOUCHLINE)} - 395.0 - pa.y;
    float aa = max(max(fpx.x, fpx.y), .5);
    if (abs(yy) < 52 + aa)
    {{
        for (int label = 0; label < 4; ++label)
        {{
            float cx = ({_f(C.GOAL_LINE)} - 100 * labels[label] - 140) * sgn.x;
            float xx = (pw.x - cx) * sgn.y;
            if (abs(xx) < 100 + aa)
            {{
                for (int slot = 0; slot < 2; ++slot)
                {{
                    uint glyph = glyphs[slot == 0 ? labels[label] / 10 : labels[label] % 10];
                    float2 p = float2(xx + (slot == 0 ? 59 : -1), yy);
                    for (int i = 0; i < 7; ++i)
                    {{
                        bool horizontal = i == 0 || i == 3 || i == 6;
                        float2 d = abs(p - centres[i]) - (horizontal ? float2(22,4) : float2(4,18));
                        cover = max(cover, ((glyph >> i) & 1u) * saturate(.5 - max(d.x,d.y) / aa));
                    }}
                }}
                // Three stems and a joined top read as a lower-case metre suffix from the broadcast side.
                for (int stem = 0; stem < 3; ++stem)
                {{
                    float2 d = abs(float2(xx - (42 + 19 * stem), yy + 13)) - float2(3.5, 23);
                    cover = max(cover, saturate(.5 - max(d.x,d.y) / aa));
                }}
                float2 top = abs(float2(xx - 61, yy - 10)) - float2(19,3.5);
                cover = max(cover, saturate(.5 - max(top.x,top.y) / aa));
            }}
        }}
    }}
}}""")
    return "\n".join(lines)


def turf_hlsl(stats):
    """The M_PitchTurf Custom node body. ``stats`` holds the mean colour/ORH of the grass and soil scans."""
    grass, soil = stats["grass"], stats["soil"]
    body = """
// ---- pitch frame: X to the right goal, Y is Unreal Y (positive toward the near, broadcast side), centimetres
float2 P = float2((UV.x - 0.5) * @PW@, (UV.y - 0.5) * @PH@);
float2 dPdx = dUVdx * float2(@PW@, @PH@);
float2 dPdy = dUVdy * float2(@PW@, @PH@);
float2 fpx = abs(dPdx) + abs(dPdy);

float4 mac = TexMacro.SampleGrad(TexMacroSampler, UV, dUVdx, dUVdy);
float4 v1 = TexVar.SampleGrad(TexVarSampler, P / 410.0, dPdx / 410.0, dPdy / 410.0);
float4 v2 = TexVar.SampleGrad(TexVarSampler, P / 1370.0 + 0.37, dPdx / 1370.0, dPdy / 1370.0);
float4 v3 = TexVar.SampleGrad(TexVarSampler, P / 97.0 + 0.71, dPdx / 97.0, dPdy / 97.0);
@GRASS@
@SOIL@
float hG = gORH.z;

// ---- wear, scuffs, dryness and patches
float wearV = saturate(mac.r * WearAmount);
float scuffV = saturate(mac.b * ScuffAmount);
float ragged = (v3.b - 0.5) * 0.9 + (v1.g - 0.5) * 0.6;
float tSoil = wearV * 1.45 + scuffV * 0.5 + ragged * 0.35 * saturate(wearV * 3.0) - hG * 0.5;
float bw = smoothstep(0.50, 1.0, tSoil);
float dry = saturate(Dryness * (0.35 + 1.3 * mac.a) + 0.45 * wearV + (v2.r - 0.5) * 0.3 * Dryness);
float pv = (mac.g - 0.5) * 2.0 * Patchiness + (v1.r - 0.5) * 0.9 + (v2.a - 0.5) * 0.9;

float3 gA = gBC;
float gLum = dot(gA, float3(0.2126, 0.7152, 0.0722));
gA = lerp(gA, float3(0.46, 0.36, 0.14) * (gLum * 2.1 + 0.02), saturate(dry * 0.9));
gA = gA * GrassTint * max(1.0 + pv * 0.22, 0.4);
gA = lerp(gA, gA * float3(1.10, 1.04, 0.75), saturate(pv * 0.5));
float3 sA = sBC * SoilTint * lerp(1.0, 0.6, Wetness);

// ---- mowing: stripe sign, lean direction and the view-dependent light/dark response
float sw = max(StripeWidth, 100.0);
float2 mp = P;
mp.x += (sin(P.y * 0.0029 + 0.8) * 5.5 + sin(P.y * 0.0087 + 2.2) * 2.5) * StripeWobble;
float2 rp = (StripeMode > 1.5) ? float2(mp.x + mp.y, mp.x - mp.y) * 0.70710678 : mp;
float cA = floor(rp.x / sw);
float cB = floor(rp.y / sw);
float fA = frac(rp.x / sw);
float fB = frac(rp.y / sw);
float par = (StripeMode < 0.5) ? fmod(cA + 4096.0, 2.0) : fmod(cA + cB + 4096.0, 2.0);
float edgeA = min(fA, 1.0 - fA) * sw;
float edgeB = min(fB, 1.0 - fB) * sw;
float edgeD = (StripeMode < 0.5) ? edgeA : min(edgeA, edgeB);
float sMain = (par * 2.0 - 1.0) * saturate(edgeD / 7.0);
float jit = frac(sin(cA * 12.9898 + cB * 78.233 * step(0.5, StripeMode)) * 43758.5453) - 0.5;
float yb = max(abs(P.y) - @TOUCH@, 0.0);
float border = smoothstep(-0.5, 6.0, abs(P.y) - @TOUCH@);
float bwid = max(BorderWidth, 100.0);
float bcell = floor(yb / bwid);
float bfr = frac(yb / bwid);
float sBorder = (fmod(bcell, 2.0) * 2.0 - 1.0) * saturate(min(bfr, 1.0 - bfr) * bwid / 7.0);
float2 lean = lerp(float2(0.0, sMain), float2(sBorder, 0.0), border);
float2 vh = CamVec.xy / max(length(CamVec.xy), 0.001);
float graze = pow(saturate(1.0 - CamVec.z), 0.75);
float aLean = dot(lean, vh);
float stripeLum = 1.0 - StripeContrast * 0.48 * aLean * graze + StripeContrast * 0.10 * sMain + jit * 0.07 * StripeContrast;
gA = gA * max(stripeLum, 0.2);

// ---- compose grass and soil
float3 albedo = lerp(gA, sA, bw);
float rough = lerp(gORH.y, sORH.y, bw) * RoughnessScale;
rough = rough * (1.0 + Sheen * aLean * graze * (1.0 - bw));
rough = lerp(rough, rough * 0.55, Wetness * bw);
float ao = lerp(1.0, lerp(gORH.x, sORH.x, bw), AOStrength);
float2 nxy = lerp(gN, sN, bw) * NormalStrength + lean * StripeLean * (1.0 - bw);

// ---- paint: exact marking geometry, anti-aliased by pixel footprint, worn and broken up by the grass
float2 wob = float2(sin(P.y * 0.0131 + 1.7) + 0.5 * sin(P.y * 0.0377 + 0.2),
                    sin(P.x * 0.0117 + 0.3) + 0.5 * sin(P.x * 0.0331 + 2.4)) * 0.28;
float2 pw = P + wob;
@PAINT@
float edgeW = cover * (1.0 - cover) * 4.0;
float breakup = (hG - 0.44) * 1.6 + (v3.b - 0.5) * 0.7;
cover = saturate(cover + breakup * edgeW * 0.55);
float worn = saturate(PaintWear * (0.15 + wearV * 1.1 + (v2.g - 0.5) * 0.8 + scuffV * 0.5));
cover = cover * (1.0 - 0.7 * worn) * PaintEnabled;
float3 paintAlb = PaintColor * (0.80 + 0.35 * (hG - 0.44)) * lerp(1.0, 0.9, dry * (1.0 - bw));
albedo = lerp(albedo, paintAlb, cover * 0.93);
rough = lerp(rough, 0.78, cover);
nxy = nxy * lerp(1.0, 0.75, cover);

float nl = length(nxy);
nxy = nxy * min(1.0, 0.98 / max(nl, 0.001));
OutNormal = normalize(float3(nxy, sqrt(saturate(1.0 - dot(nxy, nxy)))));
OutRoughness = saturate(rough);
OutAO = ao;
return albedo;
"""
    return (body.replace("@GRASS@", _hex_layer("g", "TexGrass", "GrassTileCm", grass["mean_bc_linear"], grass["mean_orh"]))
            .replace("@SOIL@", _hex_layer("s", "TexSoil", "SoilTileCm", soil["mean_bc_linear"], soil["mean_orh"]))
            .replace("@PAINT@", _paint_lines())
            .replace("@PW@", _f(C.SURFACE_SIZE[0])).replace("@PH@", _f(C.SURFACE_SIZE[1]))
            .replace("@TOUCH@", _f(C.TOUCHLINE)))


# --- goal paint, padding, netting, sliotar ------------------------------------------------------------------------
# Input kinds: "uv", "ddx", "ddy", "camera", "worldpos", "objpos"; ("texture", parameter, asset, sampler);
# ("scalar", default, group); ("vector", default, group). Output kinds: property name on the material.
STD = [("UV", "uv"), ("dUVdx", "ddx"), ("dUVdy", "ddy"), ("WorldPos", "worldpos"), ("ObjPos", "objpos")]
F1, F3 = "float1", "float3"

GOAL_PAINT_HLSL = """
float2 uv = UV * UVScale;
float2 dx = dUVdx * UVScale;
float2 dy = dUVdy * UVScale;
float4 bc = TexBC.SampleGrad(TexBCSampler, uv, dx, dy);
float2 nxy = TexN.SampleGrad(TexNSampler, uv, dx, dy).rg * 2.0 - 1.0;
float3 orm = TexORM.SampleGrad(TexORMSampler, uv, dx, dy).rgb;
float localZ = WorldPos.z - ObjPos.z;
float chip = saturate(orm.b * ChipAmount);
float rust = saturate(bc.a * ChipAmount * 1.3) * (1.0 - chip);
float grime = saturate(saturate(1.0 - localZ / max(GrimeHeight, 1.0)) * GrimeAmount
                       * (0.55 + 0.45 * (1.0 - orm.r) + 0.3 * (1.0 - bc.r)));
float3 tex = bc.rgb / 0.80;
float3 albedo = PaintColor * lerp(float3(0.92, 0.92, 0.92), tex, TextureAmount);
albedo = lerp(albedo, RustColor, rust * 0.85 * TextureAmount);
albedo = lerp(albedo, SteelColor, chip * TextureAmount);
albedo = lerp(albedo, float3(0.075, 0.062, 0.045), grime * 0.6 * DirtAmount);
float metal = saturate(MetalAmount * (1.0 - rust)) + chip * TextureAmount * (1.0 - MetalAmount) * (1.0 - rust);
float rough = lerp(RoughnessBase, orm.g * RoughnessScale, TextureAmount);
rough = lerp(rough, 0.52, chip * TextureAmount);
rough = lerp(rough, 0.88, saturate(rust + grime * 0.5 * DirtAmount));
float2 n2 = nxy * NormalStrength * TextureAmount;
OutNormal = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
OutRoughness = saturate(rough);
OutMetallic = saturate(metal);
OutAO = lerp(1.0, orm.r, TextureAmount);
return albedo;
"""

PADDING_HLSL = """
float4 bc = TexBC.SampleGrad(TexBCSampler, UV, dUVdx, dUVdy);
float2 nxy = TexN.SampleGrad(TexNSampler, UV, dUVdx, dUVdy).rg * 2.0 - 1.0;
float3 orm = TexORM.SampleGrad(TexORMSampler, UV, dUVdx, dUVdy).rgb;
float localZ = WorldPos.z - ObjPos.z;
float grime = saturate(1.0 - localZ / 70.0) * DirtAmount * 0.4;
float3 albedo = bc.rgb * PadTint * lerp(1.0, 0.72, grime);
float2 n2 = nxy * NormalStrength;
OutNormal = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
OutRoughness = saturate(orm.g * RoughnessScale + grime * 0.2);
OutAO = orm.r;
return albedo;
"""

NETTING_HLSL = """
float2 uv = UV * NetTiling;
float4 bc = NetBC.SampleGrad(NetBCSampler, uv, dUVdx * NetTiling, dUVdy * NetTiling);
float2 nxy = NetN.SampleGrad(NetNSampler, uv, dUVdx * NetTiling, dUVdy * NetTiling).rg * 2.0 - 1.0;
float3 albedo = bc.rgb * NetTint;
float2 n2 = nxy * NormalStrength;
OutNormal = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
OutOpacity = saturate(bc.a * OpacityScale);
OutSubsurface = albedo * Translucency;
OutRoughness = Roughness;
return albedo;
"""

SLIOTAR_HLSL = """
float3 bc = TexBC.SampleGrad(TexBCSampler, UV, dUVdx, dUVdy).rgb;
float2 nxy = TexN.SampleGrad(TexNSampler, UV, dUVdx, dUVdy).rg * 2.0 - 1.0;
float3 orm = TexORM.SampleGrad(TexORMSampler, UV, dUVdx, dUVdy).rgb;
float4 wear = TexWear.SampleGrad(TexWearSampler, UV, dUVdx, dUVdy);
float stain = saturate(wear.r * GrassStain * 1.7);
float scuff = saturate(wear.g * Scuff * 1.5);
float dirt = saturate(wear.b * Dirt * (0.35 + 0.65 * wear.a));
float3 albedo = bc * LeatherTint;
albedo = lerp(albedo, float3(0.022, 0.078, 0.012), stain * 0.62);
albedo = lerp(albedo, float3(0.075, 0.052, 0.036), dirt * 0.6);
albedo = lerp(albedo, albedo * 0.5 + 0.02, scuff * 0.5);
float rough = orm.g * RoughnessScale + stain * 0.10 + dirt * 0.22 + scuff * 0.18;
rough = lerp(rough, rough * 0.45, Wetness);
albedo = albedo * lerp(1.0, 0.72, Wetness);
float2 n2 = nxy * NormalStrength;
OutNormal = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
OutRoughness = saturate(rough);
OutAO = orm.r;
return albedo;
"""

SPECS = {
    "M_GoalPaint": {
        "folder": "Goals", "hlsl": GOAL_PAINT_HLSL, "props": {"used_with_nanite": True},
        "inputs": STD + [
            ("TexBC", "texture", "GoalPaintBC", "T_GoalPaint_BC", "color"),
            ("TexN", "texture", "GoalPaintN", "T_GoalPaint_N", "normal"),
            ("TexORM", "texture", "GoalPaintORM", "T_GoalPaint_ORM", "masks"),
            ("PaintColor", "vector", (0.80, 0.80, 0.78), "Paint"), ("SteelColor", "vector", (0.40, 0.41, 0.43), "Paint"),
            ("RustColor", "vector", (0.12, 0.045, 0.02), "Paint"),
            ("ChipAmount", "scalar", 0.45, "Paint"), ("DirtAmount", "scalar", 1.0, "Paint"),
            ("GrimeAmount", "scalar", 0.8, "Paint"), ("GrimeHeight", "scalar", 90.0, "Paint"),
            ("MetalAmount", "scalar", 0.0, "Surface"), ("TextureAmount", "scalar", 1.0, "Surface"),
            ("RoughnessBase", "scalar", 0.4, "Surface"), ("RoughnessScale", "scalar", 1.0, "Surface"),
            ("NormalStrength", "scalar", 1.0, "Surface"), ("UVScale", "scalar", 1.0, "Surface")],
        "outputs": [("", "MP_BASE_COLOR", None), ("OutNormal", "MP_NORMAL", F3), ("OutRoughness", "MP_ROUGHNESS", F1),
                    ("OutMetallic", "MP_METALLIC", F1), ("OutAO", "MP_AMBIENT_OCCLUSION", F1)],
    },
    "M_GoalPadding": {
        "folder": "Goals", "hlsl": PADDING_HLSL, "props": {"used_with_nanite": True},
        "inputs": STD + [
            ("TexBC", "texture", "PadBC", "T_GoalPad_BC", "color"), ("TexN", "texture", "PadN", "T_GoalPad_N", "normal"),
            ("TexORM", "texture", "PadORM", "T_GoalPad_ORM", "masks"),
            ("PadTint", "vector", (1.0, 1.0, 1.0), "Colour"), ("DirtAmount", "scalar", 1.0, "Wear"),
            ("RoughnessScale", "scalar", 1.0, "Surface"), ("NormalStrength", "scalar", 1.0, "Surface")],
        "outputs": [("", "MP_BASE_COLOR", None), ("OutNormal", "MP_NORMAL", F3), ("OutRoughness", "MP_ROUGHNESS", F1),
                    ("OutAO", "MP_AMBIENT_OCCLUSION", F1)],
    },
    "M_Netting": {
        "folder": "Goals", "hlsl": NETTING_HLSL,
        "props": {"two_sided": True, "dither_opacity_mask": True, "used_with_nanite": False,
                  "opacity_mask_clip_value": 0.3},
        "blend": "BLEND_MASKED", "shading": "MSM_TWO_SIDED_FOLIAGE",
        "inputs": [("UV", "uv"), ("dUVdx", "ddx"), ("dUVdy", "ddy"),
                   ("NetBC", "texture", "NetBC", "T_NetGoal_BC", "color"), ("NetN", "texture", "NetN", "T_NetGoal_N", "normal"),
                   ("NetTint", "vector", (1.0, 1.0, 1.0), "Colour"), ("NetTiling", "scalar", 1.0, "Net"),
                   ("OpacityScale", "scalar", 1.25, "Net"), ("Translucency", "scalar", 0.55, "Net"),
                   ("Roughness", "scalar", 0.85, "Surface"), ("NormalStrength", "scalar", 0.9, "Surface")],
        "outputs": [("", "MP_BASE_COLOR", None), ("OutNormal", "MP_NORMAL", F3), ("OutOpacity", "MP_OPACITY_MASK", F1),
                    ("OutSubsurface", "MP_SUBSURFACE_COLOR", F3), ("OutRoughness", "MP_ROUGHNESS", F1)],
    },
    "M_Sliotar": {
        "folder": "Sliotar", "hlsl": SLIOTAR_HLSL, "props": {},
        "inputs": [("UV", "uv"), ("dUVdx", "ddx"), ("dUVdy", "ddy"),
                   ("TexBC", "texture", "LeatherBC", "T_Sliotar_BC", "color"),
                   ("TexN", "texture", "LeatherN", "T_Sliotar_N", "normal"),
                   ("TexORM", "texture", "LeatherORM", "T_Sliotar_ORM", "masks"),
                   ("TexWear", "texture", "WearMask", "T_Sliotar_Wear_M", "masks"),
                   ("LeatherTint", "vector", (1.0, 1.0, 1.0), "Colour"), ("Dirt", "scalar", 0.0, "Wear"),
                   ("GrassStain", "scalar", 0.0, "Wear"), ("Scuff", "scalar", 0.0, "Wear"), ("Wetness", "scalar", 0.0, "Wear"),
                   ("RoughnessScale", "scalar", 1.0, "Surface"), ("NormalStrength", "scalar", 1.0, "Surface")],
        "outputs": [("", "MP_BASE_COLOR", None), ("OutNormal", "MP_NORMAL", F3), ("OutRoughness", "MP_ROUGHNESS", F1),
                    ("OutAO", "MP_AMBIENT_OCCLUSION", F1)],
    },
}

# (instance, parent, folder, scalars, vectors, textures)
INSTANCES = [
    ("MI_GoalPaint_White", "M_GoalPaint", "Goals", {"ChipAmount": 0.35, "GrimeAmount": 0.8}, {}, {}),
    ("MI_BackstopPaint_DarkSteel", "M_GoalPaint", "Goals", {"ChipAmount": 0.25, "GrimeAmount": 0.7, "RoughnessBase": 0.48},
     {"PaintColor": (0.055, 0.058, 0.062)}, {}),
    ("MI_GoalHardware_Galvanised", "M_GoalPaint", "Goals",
     {"MetalAmount": 1.0, "TextureAmount": 0.2, "RoughnessBase": 0.33, "ChipAmount": 0.0, "DirtAmount": 0.5},
     {"PaintColor": (0.60, 0.62, 0.64)}, {}),
    ("MI_GoalRubber_Black", "M_GoalPaint", "Goals", {"TextureAmount": 0.0, "RoughnessBase": 0.66, "DirtAmount": 0.0},
     {"PaintColor": (0.020, 0.020, 0.022)}, {}),
    ("MI_NetRope_White", "M_GoalPaint", "Goals", {"TextureAmount": 0.0, "RoughnessBase": 0.82, "DirtAmount": 0.0},
     {"PaintColor": (0.62, 0.62, 0.58)}, {}),
    ("MI_NetRope_Black", "M_GoalPaint", "Goals", {"TextureAmount": 0.0, "RoughnessBase": 0.82, "DirtAmount": 0.0},
     {"PaintColor": (0.022, 0.024, 0.022)}, {}),
    ("MI_GoalPadding_Yellow", "M_GoalPadding", "Goals", {}, {}, {}),
    ("MI_NetGoal_White", "M_Netting", "Goals", {"NetTiling": 1.0, "OpacityScale": 0.95}, {"NetTint": (0.96, 0.96, 0.93)}, {}),
    ("MI_NetBackstop_Green", "M_Netting", "Goals", {"NetTiling": 1.0, "OpacityScale": 0.54, "Translucency": 0.70},
     {"NetTint": (0.85, 0.88, 0.86)}, {"NetBC": "T_NetBackstop_BC", "NetN": "T_NetBackstop_N"}),
    ("MI_Sliotar_Leather", "M_Sliotar", "Sliotar", {}, {}, {}),
    ("MI_Sliotar_Worn", "M_Sliotar", "Sliotar", {"Dirt": 0.75, "GrassStain": 0.8, "Scuff": 0.85},
     {"LeatherTint": (0.92, 0.88, 0.80)}, {}),
    ("MI_Sliotar_Rib", "M_GoalPaint", "Sliotar", {"TextureAmount": 0.0, "RoughnessBase": 0.5, "DirtAmount": 0.0},
     {"PaintColor": (0.032, 0.029, 0.030)}, {}),
    ("MI_Sliotar_Thread", "M_GoalPaint", "Sliotar", {"TextureAmount": 0.0, "RoughnessBase": 0.88, "DirtAmount": 0.0},
     {"PaintColor": (0.58, 0.54, 0.44)}, {}),
]

# mesh -> (folder, nanite, {slot: instance})
MESH_SLOTS = {
    "SM_GoalPosts": ("Goals", True, ["MI_GoalPaint_White", "MI_GoalHardware_Galvanised", "MI_GoalPadding_Yellow",
                                      "MI_GoalRubber_Black"]),
    "SM_GoalNet": ("Goals", False, ["MI_NetGoal_White", "MI_NetRope_White"]),
    "SM_BackstopNet": ("Goals", False, ["MI_NetBackstop_Green", "MI_NetRope_Black"]),
    "SM_BackstopFrame": ("Goals", True, ["MI_BackstopPaint_DarkSteel", "MI_GoalHardware_Galvanised", "MI_NetRope_Black",
                                         "MI_NetRope_White"]),
    "SM_Sliotar": ("Sliotar", False, ["MI_Sliotar_Leather", "MI_Sliotar_Rib", "MI_Sliotar_Thread"]),
}