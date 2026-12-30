"""Unit tests for skyrim-armor-tear offline patcher, backup/rollback, and GUI module."""

from __future__ import annotations

import struct
import tempfile
import unittest
from pathlib import Path

from armor_tear_patcher.backup import BackupManager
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

    def test_osp_zap_disable_and_rollback(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            src = root / "TestOutfit.osp"
            src.write_text(SAMPLE_OSP, encoding="utf-8")
            self.assertEqual(find_zap_sliders(src), ["ZapUnderBody"])

            out_dir = root / "ArmorTear_Output"
            slider_dir = out_dir / "CalienteTools" / "BodySlide" / "SliderSets"
            mgr = BackupManager(out_dir / ".armor_tear_backups")

            # Existing file that will be overwritten
            slider_dir.mkdir(parents=True)
            existing_osp = slider_dir / "TestOutfit.osp"
            existing_osp.write_text("<Original />", encoding="utf-8")

            # New file that will be created
            manifest_file = out_dir / "armor_tear_manifest.json"

            session = mgr.begin_snapshot("test-run", output_dir=out_dir)
            res = patch_osp_disable_zaps(src, slider_dir, dry_run=False, snapshot=session)
            self.assertTrue(res.modified)
            self.assertEqual(res.zaps_disabled, 1)
            self.assertEqual(find_zap_sliders(existing_osp), [])

            session.record_before_write(manifest_file)
            manifest_file.write_text("{}", encoding="utf-8")
            snap = session.commit()
            self.assertIsNotNone(snap)
            self.assertEqual(len(mgr.list_snapshots()), 1)

            # Rollback must restore <Original /> and delete manifest_file
            rb = mgr.rollback()
            self.assertEqual(rb.errors, [])
            self.assertEqual(rb.restored_files, 1)
            self.assertEqual(rb.deleted_files, 1)
            self.assertEqual(existing_osp.read_text(encoding="utf-8"), "<Original />")
            self.assertFalse(manifest_file.exists())
            self.assertTrue(mgr.list_snapshots()[0].rolled_back)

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

    def test_gui_module_imports(self) -> None:
        from armor_tear_patcher import gui

        self.assertTrue(callable(gui.launch_gui))

    def test_phase2_nif_patcher_plan_and_offset(self) -> None:
        from armor_tear_patcher.nif_patcher import _apply_negative_normal_offset, has_sibling_tri_morph, patch_nif_file

        shifted = _apply_negative_normal_offset([(1.0, 2.0, 3.0)], [(0.0, 0.0, 2.0)], -0.5)
        self.assertAlmostEqual(shifted[0][0], 1.0)
        self.assertAlmostEqual(shifted[0][1], 2.0)
        self.assertAlmostEqual(shifted[0][2], 2.5)

        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "armor_1.nif"
            src.write_bytes(_build_minimal_sse_nif(["NiNode", "BSTriShape", "BSLightingShaderProperty"]))
            self.assertFalse(has_sibling_tri_morph(src))

            # Add sibling BodySlide/OBody .tri morph file
            (Path(td) / "armor.tri").write_bytes(b"FRTRI003")
            self.assertTrue(has_sibling_tri_morph(src))

            ref_body = Path(td) / "femalebody_1.nif"
            ref_body.write_bytes(_build_minimal_sse_nif(["NiNode", "BSTriShape"]))

            res = patch_nif_file(src, Path(td) / "out" / "armor_1.nif", reference_body_nif=ref_body, dry_run=True)
            self.assertEqual(res.error, "")
            self.assertTrue(res.obody_morph_detected)
            self.assertFalse(res.body_replaced)
            self.assertIn(res.backend, {"pynifly", "plan_only"})

    def test_phase3_cs_shader_patch_and_rollback(self) -> None:
        from armor_tear_patcher.cs_shader_patcher import INCLUDE_MARKER, EVAL_MARKER, patch_cs_lighting_hlsl

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            lighting = root / "Lighting.hlsl"
            lighting.write_text(
                "cbuffer AlphaTestRefBuffer : register(b11) { float ref; };\n"
                "void main() {\n\tfloat4 baseColor = 1;\n\tmaterial.BaseColor = baseColor.xyz;\n}\n",
                encoding="utf-8",
            )
            vol = root / "ArmorTearVolumeMask.hlsl"
            vol.write_text("// volume shader\n", encoding="utf-8")
            out_dir = root / "ArmorTear_Output"

            mgr = BackupManager(out_dir / ".armor_tear_backups")
            sess = mgr.begin_snapshot("cs-test", output_dir=out_dir)
            res = patch_cs_lighting_hlsl(lighting, vol, out_dir, dry_run=False, snapshot=sess)
            sess.commit()

            self.assertEqual(res.error, "")
            self.assertTrue(res.modified)
            self.assertGreaterEqual(res.eval_injections, 1)
            patched_text = Path(res.output_lighting_hlsl).read_text(encoding="utf-8")
            self.assertIn(INCLUDE_MARKER, patched_text)
            self.assertIn(EVAL_MARKER, patched_text)
            self.assertIn("defined(PSHADER)", patched_text)
            self.assertTrue(Path(res.output_volume_hlsl).is_file())

            rb = mgr.rollback()
            self.assertEqual(rb.errors, [])
            self.assertEqual(rb.deleted_files, 2)
            self.assertFalse(Path(res.output_lighting_hlsl).exists())


if __name__ == "__main__":
    unittest.main()
