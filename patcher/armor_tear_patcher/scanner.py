"""MO2 outfit mod scanner and runtime manifest generator."""

from __future__ import annotations

import json
from dataclasses import asdict, dataclass, field
from pathlib import Path

from .nif_inspector import inspect_nif
from .osp_patcher import find_zap_sliders


@dataclass
class ModScanEntry:
    mod_name: str
    category: str  # osp_with_zap | osp_no_zap | loose_nif_only | bsa_only | no_mesh
    osp_count: int = 0
    zap_slider_count: int = 0
    nif_count: int = 0
    sse_nif_count: int = 0
    nifs_with_alpha: int = 0
    nifs_needing_alpha: int = 0
    bsa_count: int = 0
    has_hdt_smp: bool = False
    plugins: list[str] = field(default_factory=list)
    osp_files: list[str] = field(default_factory=list)


def load_mo2_enabled_mods(modlist_path: Path, separator: str | None = None) -> list[str]:
    """Read enabled mod names from an MO2 modlist.txt.

    If `separator` is provided (e.g. '추가 복장'), only returns enabled mods
    positioned under that separator in the MO2 UI (i.e. above `-<separator>_separator`
    in modlist.txt until the next separator or top of file).
    """
    lines = modlist_path.read_text(encoding="utf-8", errors="replace").splitlines()
    if separator is None:
        return [ln[1:] for ln in lines if ln.startswith("+")]

    target = f"-{separator}_separator"
    try:
        sep_idx = lines.index(target)
    except ValueError:
        return []

    mods: list[str] = []
    for i in range(sep_idx - 1, -1, -1):
        ln = lines[i]
        if ln.endswith("_separator"):
            break
        if ln.startswith("+"):
            mods.append(ln[1:])
    return mods


def scan_mod_dir(mod_dir: Path, inspect_nifs: bool = True) -> ModScanEntry:
    """Scan a single MO2 mod folder for .osp, .nif, .bsa, HDT-SMP, and plugins."""
    osps = list(mod_dir.rglob("*.osp"))
    nifs = list(mod_dir.rglob("*.nif"))
    bsas = list(mod_dir.glob("*.bsa"))
    plugins = [
        p.name
        for p in mod_dir.iterdir()
        if p.is_file() and p.suffix.lower() in {".esp", ".esl", ".esm"}
    ]
    has_smp = any(
        "hdt" in str(x).lower() or "smp" in str(x).lower()
        for x in mod_dir.rglob("*.xml")
    )

    zap_count = 0
    for osp in osps:
        zap_count += len(find_zap_sliders(osp))

    sse_nifs = 0
    with_alpha = 0
    needing_alpha = 0
    if inspect_nifs:
        for nif in nifs:
            info = inspect_nif(nif)
            if info.is_sse:
                sse_nifs += 1
            if info.has_alpha_property:
                with_alpha += 1
            elif info.needs_alpha_patch:
                needing_alpha += 1

    if osps:
        category = "osp_with_zap" if zap_count > 0 else "osp_no_zap"
    elif nifs:
        category = "loose_nif_only"
    elif bsas:
        category = "bsa_only"
    else:
        category = "no_mesh"

    return ModScanEntry(
        mod_name=mod_dir.name,
        category=category,
        osp_count=len(osps),
        zap_slider_count=zap_count,
        nif_count=len(nifs),
        sse_nif_count=sse_nifs,
        nifs_with_alpha=with_alpha,
        nifs_needing_alpha=needing_alpha,
        bsa_count=len(bsas),
        has_hdt_smp=has_smp,
        plugins=sorted(plugins),
        osp_files=[str(o.relative_to(mod_dir)) for o in osps],
    )


def build_manifest(entries: list[ModScanEntry]) -> dict:
    """Build armor_tear_manifest.json consumed by the SKSE runtime plugin."""
    supported_plugins: dict[str, dict] = {}
    for entry in entries:
        if entry.category in {"no_mesh", "bsa_only"}:
            continue
        for plugin in entry.plugins:
            supported_plugins[plugin] = {
                "mod_name": entry.mod_name,
                "category": entry.category,
                "has_hdt_smp": entry.has_hdt_smp,
                "nifs_with_alpha": entry.nifs_with_alpha,
                "nifs_needing_alpha": entry.nifs_needing_alpha,
                "alpha_ready": entry.nifs_with_alpha > 0,
            }

    return {
        "schema_version": 1,
        "generator": "skyrim-armor-tear-patcher",
        "total_mods_scanned": len(entries),
        "supported_plugin_count": len(supported_plugins),
        "plugins": supported_plugins,
    }


def write_json(path: Path, payload: dict | list) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")


def summarize_entries(entries: list[ModScanEntry]) -> dict:
    counts = {
        "total": len(entries),
        "osp_with_zap": sum(1 for e in entries if e.category == "osp_with_zap"),
        "osp_no_zap": sum(1 for e in entries if e.category == "osp_no_zap"),
        "loose_nif_only": sum(1 for e in entries if e.category == "loose_nif_only"),
        "bsa_only": sum(1 for e in entries if e.category == "bsa_only"),
        "no_mesh": sum(1 for e in entries if e.category == "no_mesh"),
        "has_hdt_smp": sum(1 for e in entries if e.has_hdt_smp),
        "total_nifs": sum(e.nif_count for e in entries),
        "nifs_with_alpha": sum(e.nifs_with_alpha for e in entries),
        "nifs_needing_alpha": sum(e.nifs_needing_alpha for e in entries),
    }
    return {"summary": counts, "mods": [asdict(e) for e in entries]}
