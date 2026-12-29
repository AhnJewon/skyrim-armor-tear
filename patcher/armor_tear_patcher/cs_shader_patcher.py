"""Phase 3: Rollbackable Community Shaders Lighting.hlsl integration patcher.

Generates a non-destructive MO2 override copy of Community Shaders' `Lighting.hlsl`
plus `ArmorTearVolumeMask.hlsl`, wiring 3D local volume discard + frayed border
darkening into BOTH TRUE_PBR and non-PBR skinned non-skin armor paths.
"""

from __future__ import annotations

import shutil
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from .backup import SnapshotSession

INCLUDE_MARKER = "// [SkyrimArmorTear] VolumeMask include"
EVAL_MARKER = "// [SkyrimArmorTear] VolumeMask eval"

INCLUDE_SNIPPET = """
// [SkyrimArmorTear] VolumeMask include
#if defined(PSHADER)
#include "ArmorTearVolumeMask.hlsl"
#endif
"""

EVAL_SNIPPET = """
	// [SkyrimArmorTear] VolumeMask eval
#if defined(PSHADER) && !defined(FACEGEN) && !defined(FACEGEN_RGB_TINT) && !defined(SKIN) && !defined(EYE) && !defined(LANDSCAPE) && !defined(LODLANDSCAPE) && !defined(WORLD_MAP)
	if (g_TearVolumeCount > 0)
	{
		float3 tearTrueWorldPos = input.WorldPosition.xyz + FrameBuffer::CameraPosAdjust[eyeIndex].xyz;
		ArmorTearEvalResult tearEval = EvaluateArmorTearVolume(tearTrueWorldPos);
		if (tearEval.shouldDiscard)
		{
			discard;
		}
		baseColor.rgb *= tearEval.edgeDarkenFactor;
	}
#endif
"""


@dataclass
class CsShaderPatchResult:
    source_lighting_hlsl: str
    output_lighting_hlsl: str
    output_volume_hlsl: str
    eval_injections: int = 0
    modified: bool = False
    already_patched: bool = False
    error: str = ""


def find_cs_lighting_hlsl(mods_dir: Path) -> Path | None:
    """Locate Community Shaders' Shaders/Lighting.hlsl inside an MO2 mods directory."""
    for mod in sorted(mods_dir.iterdir()):
        if not mod.is_dir():
            continue
        if mod.name.lower() == "armortear_output":
            continue
        candidate = mod / "Shaders" / "Lighting.hlsl"
        if candidate.is_file():
            return candidate
    return None


def patch_cs_lighting_hlsl(
    lighting_hlsl_path: Path,
    volume_mask_hlsl_src: Path,
    output_dir: Path,
    dry_run: bool = False,
    snapshot: SnapshotSession | None = None,
) -> CsShaderPatchResult:
    """Create a patched MO2 override of Lighting.hlsl + ArmorTearVolumeMask.hlsl."""
    out_shaders = output_dir / "Shaders"
    out_lighting = out_shaders / "Lighting.hlsl"
    out_volume = out_shaders / "ArmorTearVolumeMask.hlsl"

    res = CsShaderPatchResult(
        source_lighting_hlsl=str(lighting_hlsl_path),
        output_lighting_hlsl=str(out_lighting),
        output_volume_hlsl=str(out_volume),
    )

    if not lighting_hlsl_path.is_file():
        res.error = f"Lighting.hlsl not found: {lighting_hlsl_path}"
        return res
    if not volume_mask_hlsl_src.is_file():
        res.error = f"ArmorTearVolumeMask.hlsl not found: {volume_mask_hlsl_src}"
        return res

    src = lighting_hlsl_path.read_text(encoding="utf-8", errors="replace")
    if INCLUDE_MARKER in src and EVAL_MARKER in src:
        res.already_patched = True
        return res

    # Anchor 1: Global scope right before `PS_OUTPUT main(PS_INPUT input` (works for both flat and VR)
    anchor_inc = "PS_OUTPUT main(PS_INPUT input"
    if anchor_inc in src:
        patched = src.replace(anchor_inc, INCLUDE_SNIPPET + "\n" + anchor_inc, 1)
    else:
        # Fallback for simplified/synthetic test shaders
        anchor_fb = "cbuffer AlphaTestRefBuffer : register(b11)"
        if anchor_fb in src:
            idx = src.find(anchor_fb)
            brace_end = src.find("}", idx)
            if brace_end == -1:
                res.error = "Could not locate end of AlphaTestRefBuffer cbuffer."
                return res
            insert_pos = brace_end + 1
            if insert_pos < len(src) and src[insert_pos] == ";":
                insert_pos += 1
            patched = src[:insert_pos] + "\n" + INCLUDE_SNIPPET + src[insert_pos:]
        else:
            patched = INCLUDE_SNIPPET + "\n" + src

    # Anchor 2: Inject before ALL occurrences of `material.BaseColor = baseColor.xyz;`
    # so BOTH TRUE_PBR and non-PBR (standard Skyrim armor) paths evaluate tear masking!
    anchor_eval = "material.BaseColor = baseColor.xyz;"
    occurrences = patched.count(anchor_eval)
    if occurrences == 0:
        res.error = f"Could not locate injection anchor '{anchor_eval}' in Lighting.hlsl."
        return res

    patched = patched.replace(anchor_eval, EVAL_SNIPPET + "\n\t" + anchor_eval)
    res.eval_injections = occurrences
    res.modified = True

    if not dry_run:
        out_shaders.mkdir(parents=True, exist_ok=True)
        if snapshot is not None:
            snapshot.record_before_write(out_lighting)
            snapshot.record_before_write(out_volume)
        out_lighting.write_text(patched, encoding="utf-8")
        shutil.copy2(volume_mask_hlsl_src, out_volume)

    return res
