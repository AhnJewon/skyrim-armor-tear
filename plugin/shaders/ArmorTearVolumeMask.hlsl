// Skyrim Armor Tear — Phase 5 Pre-Skinned ModelPosition 3D Local Volume Masking HLSL
// Drop-in include for Community Shaders Lighting.hlsl and Utility.hlsl (PSHADER).
//
// Evaluates up to 8 bind-pose (pre-skinned ModelPosition) 3D tear volumes with 3x3 (9) patterns:
//   0: Slash A (single razor needle-tip slit)
//   1: Slash B (X-cross razor slash)
//   2: Slash C (parallel twin razor slashes)
//   3: Tear A  (jagged sawtooth needle-tip tear)
//   4: Tear B  (L-shaped corner flap tear)
//   5: Tear C  (triple claw jagged tear)
//   6: Rip A   (irregular triangular sawtooth hole)
//   7: Rip B   (starburst impact rip)
//   8: Rip C   (shredded multi-hole cluster)
//
// Because localPos is pre-skinned ModelPosition (input.Position.xyz before bone skinning),
// tears are locked 0.0mm to the outfit vertices through walking, running, crouching, combat
// stances, and HDT-SMP physics with zero per-frame CPU bone tracking or GPU CB13 uploads!

#ifndef ARMOR_TEAR_VOLUME_MASK_HLSL
#define ARMOR_TEAR_VOLUME_MASK_HLSL

#define ARMOR_TEAR_MAX_VOLUMES 8

cbuffer ArmorTearVolumeCB : register(b13)
{
    // 3x4 affine matrix mapping submesh ModelPosition -> bind-pose skeleton space
    // (inverse of NiSkinData::rootParentToSkin; identity for ~98% of armors).
    float4 g_SkinToRoot[3];
    // xyz = bind-pose model-space hit center (Skyrim units: +X right, +Y front, +Z up), w = radius
    float4 g_TearCenterRadius[ARMOR_TEAR_MAX_VOLUMES];
    // x = jaggedness [0..1], y = patternId [0..8], z = seed, w = slashAngle (radians)
    float4 g_TearParams[ARMOR_TEAR_MAX_VOLUMES];
    uint   g_TearVolumeCount;
    float  g_EdgeDarkenWidth;     // Skyrim units around tear border
    float  g_EdgeDarkenStrength;  // [0..1] darkening factor for frayed edge
    float  g_MinClipZ;            // Lower Z cutoff in bind-pose space (0 = disabled)
};

float ArmorTearHash31(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float ArmorTearNoise3D(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = ArmorTearHash31(i + float3(0, 0, 0));
    float n100 = ArmorTearHash31(i + float3(1, 0, 0));
    float n010 = ArmorTearHash31(i + float3(0, 1, 0));
    float n110 = ArmorTearHash31(i + float3(1, 1, 0));
    float n001 = ArmorTearHash31(i + float3(0, 0, 1));
    float n101 = ArmorTearHash31(i + float3(1, 0, 1));
    float n011 = ArmorTearHash31(i + float3(0, 1, 1));
    float n111 = ArmorTearHash31(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    return lerp(lerp(nx00, nx10, f.y), lerp(nx01, nx11, f.y), f.z);
}

float2 ArmorTearRot2D(float2 p, float angle)
{
    float s, c;
    sincos(angle, s, c);
    return float2(p.x * c + p.y * s, -p.x * s + p.y * c);
}

// Smooth continuous phase shift (triangle wave avoids sawtooth wrap discontinuity at 0/1)
float ArmorTearPhaseShift(float n, float offset)
{
    return abs(frac(n + offset) * 2.0 - 1.0);
}

// Unified needle-tipped slit SDF (handles both clean Slash and jagged Tear with zero noise calls)
float ArmorTearEvalSlit(float2 uv, float r, float wScale, float jag, float seed, float n1, float n2)
{
    float halfLen = max(r * 1.55, 1.0);
    float tNorm = abs(uv.x) / halfLen;
    if (tNorm >= 1.0)
    {
        return length(float2(abs(uv.x) - halfLen, uv.y));
    }

    float t2 = saturate(1.0 - tNorm * tNorm);
    float arcSign = (frac(seed * 0.5) > 0.5) ? 1.0 : -1.0;
    float wRel = uv.y - t2 * 0.12 * r * arcSign;
    float halfW = r * wScale * pow(t2, lerp(1.85, 1.40, jag));

    // Asymmetric sawtooth ridge perturbation (pinches smoothly to 0 at tips via t2*t2)
    float ridge = 1.0 - abs(n2 * 2.0 - 1.0);
    float sideBias = sin(uv.x * 1.7 + (wRel >= 0.0 ? 0.0 : 2.4) + seed) * 0.25;
    float jagOff = ((n1 - 0.48) * 0.60 + (ridge - 0.42) * 0.70 + sideBias) * r * 0.30 * jag * (t2 * t2);
    return (abs(wRel) - jagOff) - halfW;
}

// Unified irregular triangular sawtooth hole SDF (zero noise calls)
float ArmorTearEvalHole(float2 uv, float r, float jag, float seed, float n1, float n2)
{
    float dist = length(uv);
    float ang = atan2(uv.y, uv.x);
    float tooth = abs(sin(ang * 3.0 + seed)) * 0.55 + abs(sin(ang * 7.0 - seed * 1.3)) * 0.45;
    float ridge = 1.0 - abs(n2 * 2.0 - 1.0);
    float pert = (tooth - 0.48) * 0.55 + (n1 - 0.50) * 0.75 + (ridge - 0.50) * 0.45;
    float targetR = r * 0.80;
    return dist - targetR * (1.0 + pert * 0.55 * max(jag, 0.45));
}

struct ArmorTearEvalResult
{
    bool  shouldDiscard;
    float edgeDarkenFactor; // 1.0 = intact, <1.0 = frayed darkened border
};

ArmorTearEvalResult EvaluateArmorTearVolume(float3 modelPos)
{
    ArmorTearEvalResult result;
    result.shouldDiscard = false;
    result.edgeDarkenFactor = 1.0;

    if (g_TearVolumeCount == 0u)
    {
        return result;
    }

    // Map submesh ModelPosition into bind-pose skeleton space (fixes offset submeshes)
    float4 mp = float4(modelPos, 1.0);
    float3 localPos = float3(
        dot(g_SkinToRoot[0], mp),
        dot(g_SkinToRoot[1], mp),
        dot(g_SkinToRoot[2], mp)
    );

    // Evaluate only 2 3D noise samples ONCE outside the loop (in pre-skinned ModelPosition space!)
    float nMacro = ArmorTearNoise3D(localPos * 0.48);
    float nMicro = ArmorTearNoise3D(localPos * 1.85);

    // Organic noise-jittered Z-floor cutoff (prevents exposing zapped lower legs without a flat line)
    if (g_MinClipZ > 0.5 && localPos.z < (g_MinClipZ + (nMacro - 0.5) * 3.6))
    {
        return result;
    }

    [loop]
    for (uint i = 0u; i < ARMOR_TEAR_MAX_VOLUMES; ++i)
    {
        if (i >= g_TearVolumeCount)
        {
            break;
        }

        float3 center    = g_TearCenterRadius[i].xyz;
        float  radius    = g_TearCenterRadius[i].w;
        float  jagged    = g_TearParams[i].x;
        uint   patternId = (uint)max(0.0, round(g_TearParams[i].y));
        float  seed      = g_TearParams[i].z;
        float  angle     = g_TearParams[i].w;

        float3 d = localPos - center;
        float maxReach = radius * 1.85 + g_EdgeDarkenWidth;
        if (dot(d, d) > maxReach * maxReach)
        {
            continue;
        }

        // Local torso cylinder tangent projection (prevents front hits piercing through back)
        float2 radial2 = normalize(center.xy + float2(1e-4, 0.0));
        float2 horizT  = float2(-radial2.y, radial2.x);
        if (abs(dot(d.xy, radial2)) > max(radius * 1.25, 11.0))
        {
            continue;
        }

        float2 planeUV = float2(dot(d.xy, horizT), d.z);
        float2 rotUV   = ArmorTearRot2D(planeUV, angle);

        float n1 = ArmorTearPhaseShift(nMacro, seed * 0.073);
        float n2 = ArmorTearPhaseShift(nMicro, seed * 0.137);

        uint family = patternId / 3u;
        uint sub    = patternId - family * 3u;
        bool isCleanSlash = (family == 0u);

        float sdf = 999.0;
        if (family < 2u)
        {
            float wScale = isCleanSlash ? 0.125 : 0.245;
            float jagAmt = isCleanSlash ? 0.08  : max(jagged, 0.55);

            float2 uvA = rotUV;
            if (sub == 2u)
            {
                float off = radius * (isCleanSlash ? 0.24 : 0.34);
                uvA = float2(rotUV.x, abs(rotUV.y) - off);
            }
            sdf = ArmorTearEvalSlit(uvA, radius * (sub == 0u ? 1.0 : 0.90), wScale, jagAmt, seed, n1, n2);

            if (sub == 1u)
            {
                float2 baseB = isCleanSlash ? planeUV : (planeUV - float2(radius * 0.24, -radius * 0.14));
                float2 uvB = ArmorTearRot2D(baseB, angle + (isCleanSlash ? 1.15 : 1.38));
                float sdfB = ArmorTearEvalSlit(uvB, radius * 0.80, wScale * 0.92, jagAmt, seed + 17.3, n2, n1);
                sdf = min(sdf, sdfB);
            }
            else if (sub == 2u && !isCleanSlash)
            {
                float sdfC = ArmorTearEvalSlit(rotUV, radius * 0.98, wScale * 0.85, jagAmt, seed + 11.4, n2, n1);
                sdf = min(sdf, sdfC);
            }
        }
        else
        {
            sdf = ArmorTearEvalHole(planeUV, radius * (sub == 0u ? 1.0 : 0.76), jagged, seed, n1, n2);
            if (sub == 1u)
            {
                float c1 = ArmorTearEvalSlit(rotUV, radius * 1.05, 0.14, max(jagged, 0.65), seed + 5.2, n1, n2);
                sdf = min(sdf, c1);
            }
            else if (sub == 2u)
            {
                float2 satUV = abs(planeUV) - float2(radius * 0.58, radius * 0.44);
                float h2 = ArmorTearEvalHole(satUV, radius * 0.40, jagged, seed + 13.7, n2, n1);
                sdf = min(sdf, h2);
            }
        }

        if (sdf < 0.0)
        {
            result.shouldDiscard = true;
            result.edgeDarkenFactor = 0.0;
            return result;
        }

        float localEdgeW = isCleanSlash ? (g_EdgeDarkenWidth * 0.45) : g_EdgeDarkenWidth;
        if (sdf < localEdgeW && localEdgeW > 1e-4)
        {
            float t = saturate(sdf / localEdgeW);
            float darken = lerp(1.0 - g_EdgeDarkenStrength, 1.0, t);
            result.edgeDarkenFactor = min(result.edgeDarkenFactor, darken);
        }
    }

    return result;
}

#endif // ARMOR_TEAR_VOLUME_MASK_HLSL
