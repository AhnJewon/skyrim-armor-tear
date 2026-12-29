"""CLI entry point for Skyrim Armor Tear offline patcher."""

from __future__ import annotations

import argparse
from pathlib import Path

from .backup import BackupManager
from .osp_patcher import patch_osp_disable_zaps
from .scanner import (
    build_manifest,
    load_mo2_enabled_mods,
    scan_mod_dir,
    summarize_entries,
    write_json,
)


def _resolve_mod_dirs(
    mods_dir: Path,
    modlist: Path | None,
    separator: str | None,
) -> list[Path]:
    if modlist is not None:
        names = load_mo2_enabled_mods(modlist, separator=separator)
        return [mods_dir / n for n in names if (mods_dir / n).is_dir()]
    return sorted([p for p in mods_dir.iterdir() if p.is_dir()])


def cmd_scan(args: argparse.Namespace) -> int:
    mod_dirs = _resolve_mod_dirs(Path(args.mods_dir), Path(args.modlist) if args.modlist else None, args.separator)
    entries = [scan_mod_dir(d, inspect_nifs=not args.skip_nif) for d in mod_dirs]
    report = summarize_entries(entries)
    s = report["summary"]

    print(f"Scanned {s['total']} mods:")
    print(f"  OSP with Zap sliders : {s['osp_with_zap']}")
    print(f"  OSP without Zap      : {s['osp_no_zap']}")
    print(f"  Loose .nif only      : {s['loose_nif_only']}")
    print(f"  BSA only             : {s['bsa_only']}")
    print(f"  No mesh (patch/tex)  : {s['no_mesh']}")
    print(f"  HDT-SMP XML present  : {s['has_hdt_smp']}")
    if not args.skip_nif:
        print(f"  Total .nif inspected : {s['total_nifs']}")
        print(f"    With NiAlphaProp   : {s['nifs_with_alpha']}")
        print(f"    Needs NiAlphaProp  : {s['nifs_needing_alpha']}")

    if args.report:
        write_json(Path(args.report), report)
        print(f"Report written to: {args.report}")
    if args.manifest:
        manifest = build_manifest(entries)
        write_json(Path(args.manifest), manifest)
        print(f"Manifest written to: {args.manifest} ({manifest['supported_plugin_count']} plugins)")
    return 0


def cmd_patch_osp(args: argparse.Namespace) -> int:
    mod_dirs = _resolve_mod_dirs(Path(args.mods_dir), Path(args.modlist) if args.modlist else None, args.separator)
    out_dir = Path(args.output_dir)
    out_root = out_dir / "CalienteTools" / "BodySlide" / "SliderSets"

    session = None
    if not args.dry_run:
        mgr = BackupManager(out_dir / ".armor_tear_backups")
        session = mgr.begin_snapshot(label=f"patch-osp ({len(mod_dirs)} mods)", output_dir=out_dir)

    patched_files = 0
    total_zaps = 0
    for d in mod_dirs:
        for osp in d.rglob("*.osp"):
            res = patch_osp_disable_zaps(osp, out_root, dry_run=args.dry_run, snapshot=session)
            if res.modified:
                patched_files += 1
                total_zaps += res.zaps_disabled
                if args.verbose:
                    print(f"[PATCH] {d.name} / {osp.name}: disabled {res.zaps_disabled} zap(s)")

    if session is not None:
        snap = session.commit()
        if snap:
            print(f"[BACKUP] Snapshot saved: {snap.snapshot_id} ({snap.file_count} files tracked)")

    mode = "DRY-RUN" if args.dry_run else "APPLIED"
    print(f"[{mode}] Patched {patched_files} .osp file(s), neutralized {total_zaps} Zap slider(s).")
    if not args.dry_run and patched_files > 0:
        print(f"Output directory: {out_dir}")
    return 0


def cmd_backups(args: argparse.Namespace) -> int:
    mgr = BackupManager(Path(args.output_dir) / ".armor_tear_backups")
    snaps = mgr.list_snapshots()
    if not snaps:
        print("No backup snapshots found.")
        return 0
    for s in snaps:
        status = "ROLLED_BACK" if s.rolled_back else "ACTIVE"
        print(f"{s.snapshot_id} | {s.created_at} | {s.file_count:4d} files | {status:11s} | {s.label}")
    return 0


def cmd_rollback(args: argparse.Namespace) -> int:
    mgr = BackupManager(Path(args.output_dir) / ".armor_tear_backups")
    res = mgr.rollback(snapshot_id=args.snapshot_id)
    if res.errors:
        for err in res.errors:
            print(f"[WARN] {err}")
    print(f"[ROLLBACK] Snapshot={res.snapshot_id} | Restored={res.restored_files} | Deleted={res.deleted_files}")
    return 0 if not res.errors else 1


def cmd_gui(_args: argparse.Namespace) -> int:
    from .gui import launch_gui

    return launch_gui()


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="armor-tear-patcher",
        description="Skyrim Armor Tear offline .osp/.nif scanner, Zap-disable patcher, rollback manager, and GUI.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_scan = sub.add_parser("scan", help="Scan MO2 outfit mods and optionally generate manifest/report.")
    p_scan.add_argument("--mods-dir", required=True, help="Path to MO2 mods directory.")
    p_scan.add_argument("--modlist", help="Optional path to MO2 profile modlist.txt.")
    p_scan.add_argument("--separator", help="Optional MO2 separator name to filter mods under it.")
    p_scan.add_argument("--skip-nif", action="store_true", help="Skip binary .nif header inspection.")
    p_scan.add_argument("--report", help="Output path for detailed scan_report.json.")
    p_scan.add_argument("--manifest", help="Output path for runtime armor_tear_manifest.json.")
    p_scan.set_defaults(func=cmd_scan)

    p_osp = sub.add_parser("patch-osp", help="Generate Zap-disabled BodySlide .osp overrides with automatic backup.")
    p_osp.add_argument("--mods-dir", required=True, help="Path to MO2 mods directory.")
    p_osp.add_argument("--modlist", help="Optional path to MO2 profile modlist.txt.")
    p_osp.add_argument("--separator", help="Optional MO2 separator name to filter mods under it.")
    p_osp.add_argument("--output-dir", required=True, help="Output MO2 mod folder for patched .osp files.")
    p_osp.add_argument("--dry-run", action="store_true", help="Inspect without writing files.")
    p_osp.add_argument("--verbose", action="store_true", help="Print every patched .osp file.")
    p_osp.set_defaults(func=cmd_patch_osp)

    p_bk = sub.add_parser("backups", help="List available backup snapshots.")
    p_bk.add_argument("--output-dir", required=True, help="Patch output folder containing .armor_tear_backups.")
    p_bk.set_defaults(func=cmd_backups)

    p_rb = sub.add_parser("rollback", help="Rollback a patch snapshot (defaults to latest active snapshot).")
    p_rb.add_argument("--output-dir", required=True, help="Patch output folder containing .armor_tear_backups.")
    p_rb.add_argument("--snapshot-id", help="Specific snapshot ID to rollback (optional).")
    p_rb.set_defaults(func=cmd_rollback)

    p_gui = sub.add_parser("gui", help="Launch desktop GUI window.")
    p_gui.set_defaults(func=cmd_gui)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
