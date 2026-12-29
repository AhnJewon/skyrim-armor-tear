"""BodySlide (.osp) Zap-disable patcher for generating full-body armor projects."""

from __future__ import annotations

import shutil
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from .backup import SnapshotSession


@dataclass
class OspPatchResult:
    source_osp: str
    output_osp: str
    slider_sets_total: int = 0
    zaps_disabled: int = 0
    zap_names: list[str] = field(default_factory=list)
    copied_osd_files: list[str] = field(default_factory=list)
    modified: bool = False
    error: str = ""


def find_zap_sliders(osp_path: Path) -> list[str]:
    """Return names of all sliders marked zap='true' in a BodySlide .osp XML file."""
    zaps: list[str] = []
    try:
        tree = ET.parse(osp_path)
        root = tree.getroot()
    except (ET.ParseError, OSError):
        return zaps

    for slider in root.iter("Slider"):
        if slider.attrib.get("zap", "").lower() == "true":
            zaps.append(slider.attrib.get("name", "<unnamed>"))
    return zaps


def patch_osp_disable_zaps(
    osp_path: Path,
    output_slider_sets_dir: Path,
    dry_run: bool = False,
    snapshot: SnapshotSession | None = None,
) -> OspPatchResult:
    """Create a patched copy of an .osp file with all zap='true' sliders neutralized.

    Also copies sibling .osd files referenced inside the same SliderSets folder
    so BodySlide can load the patched project cleanly as an MO2 override mod.
    """
    out_osp = output_slider_sets_dir / osp_path.name
    res = OspPatchResult(source_osp=str(osp_path), output_osp=str(out_osp))

    try:
        tree = ET.parse(osp_path)
        root = tree.getroot()
    except (ET.ParseError, OSError) as exc:
        res.error = str(exc)
        return res

    slider_sets = list(root.iter("SliderSet"))
    res.slider_sets_total = len(slider_sets)

    for slider in root.iter("Slider"):
        if slider.attrib.get("zap", "").lower() == "true":
            res.zaps_disabled += 1
            res.zap_names.append(slider.attrib.get("name", "<unnamed>"))
            # Neutralize zap so BodySlide builds full-body skin beneath armor
            slider.attrib["zap"] = "false"
            slider.attrib["default"] = "0"
            slider.attrib["hidden"] = "true"
            res.modified = True

    if res.modified and not dry_run:
        output_slider_sets_dir.mkdir(parents=True, exist_ok=True)
        if snapshot is not None:
            snapshot.record_before_write(out_osp)
        tree.write(out_osp, encoding="utf-8", xml_declaration=False)

        # Copy companion .osd files if present next to the .osp
        for osd in osp_path.parent.glob(f"{osp_path.stem}*.osd"):
            dst = output_slider_sets_dir / osd.name
            if not dst.exists():
                if snapshot is not None:
                    snapshot.record_before_write(dst)
                shutil.copy2(osd, dst)
                res.copied_osd_files.append(osd.name)

    return res
