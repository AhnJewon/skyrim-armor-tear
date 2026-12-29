"""Unit tests for skyrim-armor-tear offline patcher."""

from __future__ import annotations

import struct
import tempfile
import unittest
from pathlib import Path

from armor_tear_patcher.nif_inspector import inspect_nif
from armor_tear_patcher.osp_patcher import find_zap_sliders, patch_osp_disable_zaps
from armor_tear_patcher.scanner import build_manifest, load_mo2_enabled_mods, scan_mod_dir


def _build_minimal_sse_nif(block_types: list[str]) -> bytes:
    """Construct a minimal valid SSE/AE .nif header with the given block types."""
    buf = bytearray()
    buf.extend(b"Gamebryo File Format, Version 20.2.0.7\n")
    buf.extend(struct.pack("<IBII", 0x14020007, 1, 12, len(block_types)))
    buf.extend(struct.pack("<I", 100))  # user_version2 = 100 (SSE/AE)
    for s in (b"Author", b"Proc", b"Export"):
        buf.append(len(s) + 1)
        buf.extend(s + b"\x00")
    buf.extend(struct.pack("<H", len(block_types)))
    for bt in block_types:
        raw = bt.encode("ascii")
        buf.extend(struct.pack("<I", len(raw)))
        buf.extend(raw)
    return bytes(buf)


SAMPLE_OSP = """<SliderSetInfo version="1">
  <SliderSet name="TestOutfit">
    <DataFolder>TestOutfit</DataFolder>
    <SourceFile>TestOutfit.nif</SourceFile>
    <OutputPath>meshes\\armor\\test</OutputPath>
    <OutputFile GenWeights="true">outfit</OutputFile>
    <Slider name="Breasts" invert="false" small="0" big="100" />
    <Slider name="ZapUnderBody" invert="false" default="100" zap="true" />
  </SliderSet>
</SliderSetInfo>
"""


class PatcherTests(unittest.TestCase):
    def test_inspect_sse_nif_alpha_detection(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            p_no_alpha = Path(td) / "no_alpha.nif"
            p_no_alpha.write_bytes(_build_minimal_sse_nif(["NiNode", "BSTriShape", "BSLightingShaderProperty"]))
            info = inspect_nif(p_no_alpha)
            self.assertTrue(info.is_valid_nif)
            self.assertTrue(info.is_sse)
            self.assertFalse(info.has_alpha_property)
            self.assertTrue(info.needs_alpha_patch)

            p_alpha = Path(td) / "with_alpha.nif"
            p_alpha.write_bytes(_build_minimal_sse_nif(["NiNode", "BSTriShape", "BSLightingShaderProperty", "NiAlphaProperty"]))
            info2 = inspect_nif(p_alpha)
            self.assertTrue(info2.has_alpha_property)
            self.assertFalse(info2.needs_alpha_patch)

    def test_osp_zap_disable(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "TestOutfit.osp"
            src.write_text(SAMPLE_OSP, encoding="utf-8")
            self.assertEqual(find_zap_sliders(src), ["ZapUnderBody"])

            out_dir = Path(td) / "out"
            res = patch_osp_disable_zaps(src, out_dir, dry_run=False)
            self.assertTrue(res.modified)
            self.assertEqual(res.zaps_disabled, 1)
            self.assertEqual(find_zap_sliders(out_dir / "TestOutfit.osp"), [])

    def test_mo2_separator_and_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            modlist = root / "modlist.txt"
            modlist.write_text(
                "# MO2\n-TopSep_separator\n+OutfitA\n-DisabledB\n-추가 복장_separator\n+OtherMod\n",
                encoding="utf-8",
            )
            self.assertEqual(load_mo2_enabled_mods(modlist, separator="추가 복장"), ["OutfitA"])

            mod_a = root / "OutfitA"
            (mod_a / "CalienteTools" / "BodySlide" / "SliderSets").mkdir(parents=True)
            (mod_a / "CalienteTools" / "BodySlide" / "SliderSets" / "TestOutfit.osp").write_text(SAMPLE_OSP, encoding="utf-8")
            (mod_a / "meshes").mkdir()
            (mod_a / "meshes" / "outfit.nif").write_bytes(
                _build_minimal_sse_nif(["NiNode", "BSTriShape", "BSLightingShaderProperty", "NiAlphaProperty"])
            )
            (mod_a / "OutfitA.esp").write_bytes(b"TES4")

            entry = scan_mod_dir(mod_a)
            self.assertEqual(entry.category, "osp_with_zap")
            self.assertEqual(entry.zap_slider_count, 1)
            self.assertEqual(entry.nifs_with_alpha, 1)

            manifest = build_manifest([entry])
            self.assertEqual(manifest["supported_plugin_count"], 1)
            self.assertIn("OutfitA.esp", manifest["plugins"])


if __name__ == "__main__":
    unittest.main()
