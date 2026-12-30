"""Phase 2: Standalone .nif NiAlphaProperty auto-injector and full-body mesh patcher.

Uses PyNifly (Outfit Studio's nifly C++ core) when available for full binary
NIF editing (NiAlphaProperty injection, partial-body replacement, and vertex
negative-normal offset for clipping prevention). When PyNifly is not installed,
gracefully generates an inspection-backed patch plan without corrupting binaries.
"""

from __future__ import annotations

import math
import shutil
from dataclasses import dataclass, field
from pathlib import Path
from typing import TYPE_CHECKING

from .nif_inspector import inspect_nif

if TYPE_CHECKING:
    from .backup import SnapshotSession

# Standard Skyrim SE alpha-test (cutout) flags:
# Bit 9 = EnableTesting (512), Bits 10-12 = Greater (4 << 10 = 4096),
# Bit 0 = EnableBlending (0 = OFF, preserves crisp cutout without sorting bugs).
# 4844 (0x12EC) is the standard Bethesda/Outfit Studio cutout alpha flag value.
SKYRIM_ALPHA_CUTOUT_FLAGS = 4844
SKYRIM_ALPHA_DEFAULT_THRESHOLD = 128

SKIN_SHAPE_KEYWORDS = (
    "3ba",
    "cbbe",
    "bhunp",
    "ube",
    "femalebody",
    "malebody",
    "basebody",
    "body_0",
    "body_1",
    "hands",
    "feet",
)


@dataclass
class NifPatchResult:
    source_nif: str
    output_nif: str
    backend: str  # "pynifly" | "plan_only"
    shapes_total: int = 0
    alpha_injected: int = 0
    sheer_preserved: int = 0
    skin_shapes_skipped: int = 0
    body_replaced: bool = False
    obody_morph_detected: bool = False
    modified: bool = False
    error: str = ""
    notes: list[str] = field(default_factory=list)


def has_sibling_tri_morph(nif_path: Path) -> bool:
    """Return True if a BodySlide/OBody .tri morph file exists next to this .nif."""
    stem = nif_path.stem
    parent = nif_path.parent
    candidates = [parent / f"{stem}.tri"]
    # BodySlide emits outfit.tri for outfit_0.nif / outfit_1.nif
    if stem.endswith("_0") or stem.endswith("_1"):
        candidates.append(parent / f"{stem[:-2]}.tri")
    return any(p.is_file() for p in candidates)


def is_pynifly_available() -> bool:
    try:
        import pynifly  # type: ignore[import-not-found]  # noqa: F401

        return True
    except ImportError:
        return False


def _is_likely_skin_shape(shape_name: str, shader_type: int | None = None) -> bool:
    # BSLightingShaderProperty shader type 5 = Skin Tint, 6 = Face Tint
    if shader_type in {5, 6}:
        return True
    lower = shape_name.lower()
    return any(kw in lower for kw in SKIN_SHAPE_KEYWORDS)


def _apply_negative_normal_offset(verts: list[tuple[float, float, float]], normals: list[tuple[float, float, float]], offset: float) -> list[tuple[float, float, float]]:
    """Shrink body vertices slightly inward along vertex normals to reduce clipping."""
    if offset == 0.0 or len(verts) != len(normals):
        return verts
    out: list[tuple[float, float, float]] = []
    for (vx, vy, vz), (nx, ny, nz) in zip(verts, normals):
        mag = math.sqrt(nx * nx + ny * ny + nz * nz)
        if mag > 1e-6:
            scale = offset / mag
            out.append((vx + nx * scale, vy + ny * scale, vz + nz * scale))
        else:
            out.append((vx, vy, vz))
    return out


def patch_nif_file(
    nif_path: Path,
    output_nif: Path,
    reference_body_nif: Path | None = None,
    body_normal_offset: float = -0.05,
    obody_safe: bool = True,
    dry_run: bool = False,
    snapshot: SnapshotSession | None = None,
) -> NifPatchResult:
    """Patch a single SSE/AE .nif file for runtime Armor Tear compatibility.

    - Preserves existing alpha-blended (sheer/stocking) shapes.
    - Injects NiAlphaProperty cutout (flags=4844, threshold=128) on non-skin armor shapes.
    - Optionally injects/replaces inner skin body shape (including 0-skin vanilla plate armor)
      using a reference full-body mesh with negative normal offset to prevent idle clipping.
    - When obody_safe=True (default), skips raw .nif body replacement if a sibling .tri morph
      file is present (OBody NG outfits should use OSP Zap-disable + BodySlide Build Morphs).
    """
    info = inspect_nif(nif_path)
    if not info.is_valid_nif or not info.is_sse:
        return NifPatchResult(
            source_nif=str(nif_path),
            output_nif=str(output_nif),
            backend="plan_only",
            error=info.error or "Not an SSE/AE .nif file",
        )

    has_tri = has_sibling_tri_morph(nif_path)

    if not is_pynifly_available():
        res = NifPatchResult(
            source_nif=str(nif_path),
            output_nif=str(output_nif),
            backend="plan_only",
            obody_morph_detected=has_tri,
            modified=False,
        )
        if info.needs_alpha_patch:
            res.notes.append("Needs NiAlphaProperty injection (install PyNifly to execute binary .nif patch).")
        elif info.has_alpha_property:
            res.notes.append("Already contains NiAlphaProperty.")
        if reference_body_nif is not None and has_tri and obody_safe:
            res.notes.append("OBody .tri morph detected: skipping raw .nif body injection; use OSP Zap-disable + BodySlide Build Morphs.")
        return res

    # Full PyNifly binary patching path
    import pynifly  # type: ignore[import-not-found]

    res = NifPatchResult(
        source_nif=str(nif_path),
        output_nif=str(output_nif),
        backend="pynifly",
        obody_morph_detected=has_tri,
    )

    try:
        nif = pynifly.NifFile(str(nif_path))
        shapes = list(nif.shapes)
        res.shapes_total = len(shapes)

        skin_shapes = []
        for shape in shapes:
            shader = getattr(shape, "shader", None)
            shader_type = getattr(shader, "shader_type", None) if shader is not None else None

            if _is_likely_skin_shape(shape.name, shader_type):
                res.skin_shapes_skipped += 1
                skin_shapes.append(shape)
                continue

            has_alpha = getattr(shape, "has_alpha_property", False)
            if has_alpha:
                alpha_prop = getattr(shape, "alpha_property", None)
                flags = getattr(alpha_prop, "flags", 0) if alpha_prop is not None else 0
                if flags & 1:
                    # Bit 0 = alpha blending (sheer/stockings) — preserve untouched
                    res.sheer_preserved += 1
                continue

            # Inject standard cutout NiAlphaProperty
            if hasattr(shape, "set_alpha_property"):
                shape.set_alpha_property(flags=SKYRIM_ALPHA_CUTOUT_FLAGS, threshold=SKYRIM_ALPHA_DEFAULT_THRESHOLD)
            elif hasattr(shape, "alpha_property"):
                shape.alpha_property.flags = SKYRIM_ALPHA_CUTOUT_FLAGS
                shape.alpha_property.threshold = SKYRIM_ALPHA_DEFAULT_THRESHOLD
            res.alpha_injected += 1
            res.modified = True

        # Optional full-body injection/replacement for standalone .nif files (including 0-skin vanilla armor)
        if reference_body_nif is not None and reference_body_nif.is_file():
            if has_tri and obody_safe:
                res.notes.append(
                    "OBody .tri morph detected: skipped raw .nif body injection to avoid preset desync; "
                    "use OSP Zap-disable + BodySlide Build Morphs instead."
                )
            else:
                ref_nif = pynifly.NifFile(str(reference_body_nif))
                ref_body = next((s for s in ref_nif.shapes if _is_likely_skin_shape(s.name)), None)
                if ref_body is not None and hasattr(nif, "createShapeFromData"):
                    for old_skin in skin_shapes:
                        if hasattr(nif, "remove_shape"):
                            nif.remove_shape(old_skin)
                    verts = _apply_negative_normal_offset(list(ref_body.verts), list(ref_body.normals), body_normal_offset)
                    nif.createShapeFromData(
                        ref_body.name,
                        verts,
                        list(ref_body.tris),
                        list(ref_body.uvs),
                        list(ref_body.normals),
                    )
                    res.body_replaced = True
                    res.modified = True

        if res.modified and not dry_run:
            output_nif.parent.mkdir(parents=True, exist_ok=True)
            if snapshot is not None:
                snapshot.record_before_write(output_nif)
            nif.save(str(output_nif))
    except Exception as exc:  # noqa: BLE001
        res.error = str(exc)

    return res


def stage_passthrough_nif(
    nif_path: Path,
    output_nif: Path,
    dry_run: bool = False,
    snapshot: SnapshotSession | None = None,
) -> bool:
    """Safely copy an already alpha-ready .nif into the output override if needed."""
    if dry_run:
        return True
    output_nif.parent.mkdir(parents=True, exist_ok=True)
    if snapshot is not None:
        snapshot.record_before_write(output_nif)
    shutil.copy2(nif_path, output_nif)
    return True
