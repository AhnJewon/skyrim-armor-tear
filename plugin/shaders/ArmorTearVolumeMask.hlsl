// Skyrim Armor Tear — Phase 4 Community Shaders 3D Local Volume Masking HLSL
// Drop-in include for Community Shaders Lighting.hlsl and Utility.hlsl (PSHADER).
//
// Evaluates up to 8 actor-local 3D tear volumes with 3x3 (9) procedural damage patterns:
//   0: Slash A (single razor needle-tip slit)
//   1: Slash B (X-cross razor slash)
//   2: Slash C (parallel twin razor slashes)
//   3: Tear A  (jagged sawtooth needle-tip tear + fray)
//   4: Tear B  (L-shaped corner flap tear)
//   5: Tear C  (triple claw jagged tear)
//   6: Rip A   (irregular triangular sawtooth hole)
//   7: Rip B   (starburst impact rip with radial cracks)
//   8: Rip C   (shredded multi-hole cluster)
// Includes organic noise-jittered Z-floor cutoff so tears never expose zapped lower-leg areas.

#ifndef ARMOR_TEAR_VOLUME_MASK_HLSL
#define ARMOR_TEAR_VOLUME_MASK_HLSL

#define ARMOR_TEAR_MAX_VOLUMES 8

cbuffer ArmorTearVolumeCB : register(b13)
{
    // xyz = actor true world position (Skyrim units), w = actor yaw angle Z (radians)
    float4 g_ActorWorldPosYaw;
    // xyz = actor-local hit center (in Skyrim units), w = tear radius
    float4 g_TearCenterRadius[ARMOR_TEAR_MAX_VOLUMES];
    // x = jaggedness [0..1], y = patternId [0..8], z = seed, w = slashAngle (radians)
    float4 g_TearParams[ARMOR_TEAR_MAX_VOLUMES];
    uint   g_TearVolumeCount;
    float  g_EdgeDarkenWidth;     // Skyrim units around tear border
    float  g_EdgeDarkenStrength;  // [0..1] darkening factor for frayed edge
    float  g_MinClipZ;            // Lower Z cutoff in actor-local space (0 = disabled)
};

// Lightweight 3D value hash for procedural cloth-tear silhouettes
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
    float nxy0 = lerp(nx00, nx10, f.y);
    float nxy1 = lerp(nx01, nx11, f.y);
    return lerp(nxy0, nxy1, f.z);
}

// Signed distance to a single razor-thin needle-tipped slash (<= 0 inside)
float ArmorTearEvalSlashSDF(float2 uv, float r, float seed, float widthScale)
{
    float halfLen = max(r * 1.60, 1.0);
    float tNorm = abs(uv.x) / halfLen;
    if (tNorm >= 1.0)
    {
        return length(float2(abs(uv.x) - halfLen, uv.y));
    }
    float arcSign = (frac(seed * 0.5) > 0.5) ? 1.0 : -1.0;
    float arc = (1.0 - tNorm * tNorm) * 0.13 * r * arcSign;
    float wRel = uv.y - arc;
    float pinch = pow(saturate(1.0 - tNorm * tNorm), 1.85);
    float halfW = r * widthScale * pinch;
    float micro = (ArmorTearNoise3D(float3(uv.x * 1.5 + seed, uv.y * 1.5, seed)) - 0.5) * 0.12 * halfW;
    return (abs(wRel) + micro) - halfW;
}

// Signed distance to a single sharp-tipped jagged sawtooth tear (<= 0 inside)
float ArmorTearEvalTearSDF(float2 uv, float r, float jagged, float seed, float widthScale)
{
    float halfLen = max(r * 1.50, 1.0);
    float tNorm = abs(uv.x) / halfLen;
    if (tNorm >= 1.0)
    {
        return length(float2(abs(uv.x) - halfLen, uv.y));
    }
    float arcSign = (frac(seed * 0.37) > 0.5) ? 1.0 : -1.0;
    float arc = (1.0 - tNorm * tNorm) * 0.12 * r * arcSign;
    float wRel = uv.y - arc;

    float tipPinch = pow(saturate(1.0 - tNorm * tNorm), 1.45);
    float baseHalfW = r * widthScale * tipPinch;

    float nMacro = ArmorTearNoise3D(float3(uv.x * 0.72 + seed, uv.y * 0.45, seed * 0.3));
    float nSaw   = ArmorTearNoise3D(float3(uv.x * 2.35 - seed * 0.8, uv.y * 0.85, seed * 0.6));
    float sawTooth = 1.0 - abs(nSaw * 2.0 - 1.0);
    float sideSign = (wRel >= 0.0) ? 1.0 : -1.0;
    float nSide = ArmorTearNoise3D(float3(uv.x * 1.55 + sideSign * 19.3 + seed, sideSign * 7.1, seed * 0.2));

    float toothAmp = r * 0.32 * max(jagged, 0.35) * pow(saturate(1.0 - tNorm * tNorm), 1.15);
    float jaggedOffset = ((nMacro - 0.48) * 0.55 + (sawTooth - 0.42) * 0.72 + (nSide - 0.5) * 0.55) * toothAmp;

    // Subtle stray fiber bridge across narrow tear gaps
    float threadWave = abs(sin(uv.x * 3.1 + seed * 2.0));
    float bridge = (threadWave > 0.94 && abs(wRel) < baseHalfW * 0.80 && nMacro > 0.52) ? baseHalfW * 0.90 : 0.0;

    return (abs(wRel) - jaggedOffset + bridge) - baseHalfW;
}

// Signed distance to an irregular triangular sawtooth hole (<= 0 inside)
float ArmorTearEvalRipSDF(float2 uv, float3 localPos, float r, float jagged, float seed)
{
    float dist = length(uv);
    float ang = atan2(uv.y, uv.x);
    float toothA = abs(sin(ang * 3.0 + seed)) * 0.55;
    float toothB = abs(sin(ang * 7.0 - seed * 1.3)) * 0.45;
    float n1 = ArmorTearNoise3D(localPos * 0.52 + seed);
    float n2 = ArmorTearNoise3D(localPos * 1.85 - seed * 0.7);
    float ridge = 1.0 - abs(n2 * 2.0 - 1.0);
    float teeth = (toothA + toothB - 0.48) * 0.55 + (n1 - 0.5) * 0.75 + (ridge - 0.5) * 0.45;
    float targetR = r * 0.82;
    return dist - targetR * (1.0 + teeth * 0.55 * max(jagged, 0.45));
}

float2 ArmorTearRot2D(float2 p, float angle)
{
    float s, c;
    sincos(angle, s, c);
    return float2(p.x * c + p.y * s, -p.x * s + p.y * c);
}

struct ArmorTearEvalResult
{
    bool  shouldDiscard;
    float edgeDarkenFactor; // 1.0 = intact, <1.0 = frayed darkened border
};

ArmorTearEvalResult EvaluateArmorTearVolume(float3 trueWorldPos)
{
    ArmorTearEvalResult result;
    result.shouldDiscard = false;
    result.edgeDarkenFactor = 1.0;

    // Transform true world position into actor-local coordinates
    float3 rel = trueWorldPos - g_ActorWorldPosYaw.xyz;
    // Fast spatial reject: ignore pixels far from the target actor
    if (dot(rel, rel) > 22500.0) // 150^2 Skyrim units
    {
        return result;
    }

    float s, c;
    sincos(g_ActorWorldPosYaw.w, s, c);
    float3 localPos = float3(
        rel.x * c - rel.y * s,
        rel.x * s + rel.y * c,
        rel.z
    );

    // Organic noise-jittered Z-floor cutoff (prevents exposing zapped legs without a flat line)
    if (g_MinClipZ > 0.5)
    {
        float zJitter = (ArmorTearNoise3D(localPos * 0.42) - 0.5) * 3.8;
        if (localPos.z < (g_MinClipZ + zJitter))
        {
            return result;
        }
    }

    [loop]
    for (uint i = 0; i < ARMOR_TEAR_MAX_VOLUMES; ++i)
    {
        if (i >= g_TearVolumeCount)
        {
            break;
        }

        float3 center    = g_TearCenterRadius[i].xyz;
        float  radius    = g_TearCenterRadius[i].w;
        float  jagged    = g_TearParams[i].x;
        int    patternId = (int)round(g_TearParams[i].y);
        float  seed      = g_TearParams[i].z;
        float  angle     = g_TearParams[i].w;

        float3 d = localPos - center;
        // Fast bounding reject (largest pattern extends ~1.8x radius)
        float maxReach = radius * 1.9 + g_EdgeDarkenWidth;
        if (dot(d, d) > maxReach * maxReach)
        {
            continue;
        }

        // Project onto local torso cylinder tangent plane so front hits don't pierce the back
        float2 radial2 = normalize(center.xy + float2(1e-4, 0.0));
        float2 horizT  = float2(-radial2.y, radial2.x);
        float  depthN  = dot(d.xy, radial2);
        if (abs(depthN) > max(radius * 1.25, 11.0))
        {
            continue;
        }

        float2 planeUV = float2(dot(d.xy, horizT), d.z);
        float2 rotUV   = ArmorTearRot2D(planeUV, angle);

        float sdf = 999.0;
        bool isCleanSlash = false;

        if (patternId == 0)
        {
            // Slash A: single razor needle-tip slit
            sdf = ArmorTearEvalSlashSDF(rotUV, radius, seed, 0.13);
            isCleanSlash = true;
        }
        else if (patternId == 1)
        {
            // Slash B: X-cross razor slash
            float s1 = ArmorTearEvalSlashSDF(rotUV, radius * 0.92, seed, 0.12);
            float2 rotUV2 = ArmorTearRot2D(planeUV, angle + 1.15);
            float s2 = ArmorTearEvalSlashSDF(rotUV2, radius * 0.85, seed + 17.3, 0.12);
            sdf = min(s1, s2);
            isCleanSlash = true;
        }
        else if (patternId == 2)
        {
            // Slash C: parallel twin razor slashes
            float off = radius * 0.24;
            float s1 = ArmorTearEvalSlashSDF(rotUV + float2(-radius * 0.10, -off), radius * 0.90, seed, 0.105);
            float s2 = ArmorTearEvalSlashSDF(rotUV + float2( radius * 0.10,  off), radius * 0.82, seed + 9.7, 0.105);
            sdf = min(s1, s2);
            isCleanSlash = true;
        }
        else if (patternId == 3)
        {
            // Tear A: single jagged sawtooth tear
            sdf = ArmorTearEvalTearSDF(rotUV, radius, jagged, seed, 0.25);
        }
        else if (patternId == 4)
        {
            // Tear B: L-shaped corner flap tear
            float t1 = ArmorTearEvalTearSDF(rotUV, radius * 0.92, jagged, seed, 0.24);
            float2 cornerUV = ArmorTearRot2D(planeUV - float2(radius * 0.25, -radius * 0.15), angle + 1.38);
            float t2 = ArmorTearEvalTearSDF(cornerUV, radius * 0.72, jagged, seed + 23.1, 0.22);
            sdf = min(t1, t2);
        }
        else if (patternId == 5)
        {
            // Tear C: triple claw jagged tear
            float off = radius * 0.36;
            float t1 = ArmorTearEvalTearSDF(rotUV + float2(0.0, -off), radius * 0.78, jagged, seed, 0.17);
            float t2 = ArmorTearEvalTearSDF(rotUV,                     radius * 0.95, jagged, seed + 11.4, 0.19);
            float t3 = ArmorTearEvalTearSDF(rotUV + float2(0.0,  off), radius * 0.76, jagged, seed + 29.8, 0.17);
            sdf = min(t1, min(t2, t3));
        }
        else if (patternId == 6)
        {
            // Rip A: irregular triangular sawtooth hole
            sdf = ArmorTearEvalRipSDF(planeUV, localPos, radius, jagged, seed);
        }
        else if (patternId == 7)
        {
            // Rip B: starburst impact rip (central hole + 2 crossing cracks)
            float hole = ArmorTearEvalRipSDF(planeUV, localPos, radius * 0.74, jagged, seed);
            float c1 = ArmorTearEvalTearSDF(rotUV, radius * 1.05, jagged, seed + 5.2, 0.14);
            float c2 = ArmorTearEvalTearSDF(ArmorTearRot2D(planeUV, angle + 1.57), radius * 0.92, jagged, seed + 19.6, 0.14);
            sdf = min(hole, min(c1, c2));
        }
        else
        {
            // Rip C (8+): shredded multi-hole cluster
            float h1 = ArmorTearEvalRipSDF(planeUV, localPos, radius * 0.75, jagged, seed);
            float h2 = ArmorTearEvalRipSDF(planeUV - float2(radius * 0.62,  radius * 0.42), localPos, radius * 0.42, jagged, seed + 13.7);
            float h3 = ArmorTearEvalRipSDF(planeUV - float2(-radius * 0.55, -radius * 0.48), localPos, radius * 0.38, jagged, seed + 31.4);
            sdf = min(h1, min(h2, h3));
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
