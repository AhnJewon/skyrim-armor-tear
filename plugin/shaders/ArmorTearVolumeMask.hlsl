// Skyrim Armor Tear — Phase 3 Community Shaders 3D Local Volume Masking HLSL
// Drop-in include for Community Shaders Lighting.hlsl pixel shader (PSHADER).
//
// Evaluates up to 8 actor-local 3D tear spheres with procedural jagged edges
// and darkened frayed border shading (mitigating zero-thickness alpha edges).

#ifndef ARMOR_TEAR_VOLUME_MASK_HLSL
#define ARMOR_TEAR_VOLUME_MASK_HLSL

#define ARMOR_TEAR_MAX_VOLUMES 8

cbuffer ArmorTearVolumeCB : register(b13)
{
    // xyz = actor true world position (Skyrim units), w = actor yaw angle Z (radians)
    float4 g_ActorWorldPosYaw;
    // xyz = actor-local hit center (in Skyrim units), w = tear radius
    float4 g_TearCenterRadius[ARMOR_TEAR_MAX_VOLUMES];
    // x = jaggedness [0..1], y = intensity [0..1], z = seed, w = unused
    float4 g_TearParams[ARMOR_TEAR_MAX_VOLUMES];
    uint   g_TearVolumeCount;
    float  g_EdgeDarkenWidth;     // Skyrim units around tear border
    float  g_EdgeDarkenStrength;  // [0..1] darkening factor for frayed edge
    float  g_TearStageNorm;       // [0..1] overall tear stage
};

// Lightweight 3D value hash for jagged cloth-tear silhouette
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
    // Fast spatial reject: ignore pixels far from the target actor (e.g. NPCs)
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

    [unroll]
    for (uint i = 0; i < ARMOR_TEAR_MAX_VOLUMES; ++i)
    {
        if (i >= g_TearVolumeCount)
        {
            break;
        }

        float3 center = g_TearCenterRadius[i].xyz;
        float  radius = g_TearCenterRadius[i].w;
        float  jagged = g_TearParams[i].x;
        float  seed   = g_TearParams[i].z;

        float dist = length(localPos - center);
        // Multi-frequency procedural cloth rip perturbation
        float n1 = ArmorTearNoise3D(localPos * 0.45 + seed);
        float n2 = ArmorTearNoise3D(localPos * 1.60 - seed * 0.7);
        float noiseOffset = ((n1 * 0.65 + n2 * 0.35) - 0.5) * 2.0 * jagged * radius * 0.45;
        float effectiveDist = dist + noiseOffset;

        if (effectiveDist < radius)
        {
            result.shouldDiscard = true;
            result.edgeDarkenFactor = 0.0;
            return result;
        }

        float border = effectiveDist - radius;
        if (border < g_EdgeDarkenWidth && g_EdgeDarkenWidth > 1e-4)
        {
            float t = saturate(border / g_EdgeDarkenWidth);
            float darken = lerp(1.0 - g_EdgeDarkenStrength, 1.0, t);
            result.edgeDarkenFactor = min(result.edgeDarkenFactor, darken);
        }
    }

    return result;
}

#endif // ARMOR_TEAR_VOLUME_MASK_HLSL
