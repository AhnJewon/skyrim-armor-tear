"""Snapshot backup and rollback manager for Skyrim Armor Tear offline patcher."""

from __future__ import annotations

import json
import shutil
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path


@dataclass
class BackupEntry:
    original_path: str
    existed: bool
    backup_rel: str = ""


@dataclass
class SnapshotInfo:
    snapshot_id: str
    created_at: str
    label: str
    output_dir: str
    file_count: int
    rolled_back: bool = False
    entries: list[BackupEntry] = field(default_factory=list)


@dataclass
class RollbackResult:
    snapshot_id: str
    restored_files: int = 0
    deleted_files: int = 0
    errors: list[str] = field(default_factory=list)


class BackupManager:
    """Manages timestamped pre-patch snapshots and one-click rollback."""

    def __init__(self, backup_root: Path) -> None:
        self.backup_root = backup_root

    def _snapshot_dir(self, snapshot_id: str) -> Path:
        return self.backup_root / snapshot_id

    def begin_snapshot(self, label: str, output_dir: Path) -> SnapshotSession:
        ts = datetime.now(timezone.utc).strftime("%Y%m%d_%H%M%S_%f")
        snap_dir = self._snapshot_dir(ts)
        snap_dir.mkdir(parents=True, exist_ok=True)
        return SnapshotSession(
            snapshot_id=ts,
            label=label,
            output_dir=output_dir,
            snap_dir=snap_dir,
        )

    def list_snapshots(self) -> list[SnapshotInfo]:
        if not self.backup_root.is_dir():
            return []
        snaps: list[SnapshotInfo] = []
        for meta_file in sorted(self.backup_root.glob("*/snapshot.json"), reverse=True):
            try:
                raw = json.loads(meta_file.read_text(encoding="utf-8"))
                entries = [BackupEntry(**e) for e in raw.get("entries", [])]
                snaps.append(
                    SnapshotInfo(
                        snapshot_id=raw["snapshot_id"],
                        created_at=raw["created_at"],
                        label=raw.get("label", ""),
                        output_dir=raw.get("output_dir", ""),
                        file_count=len(entries),
                        rolled_back=bool(raw.get("rolled_back", False)),
                        entries=entries,
                    )
                )
            except (OSError, KeyError, json.JSONDecodeError):
                continue
        return snaps

    def rollback(self, snapshot_id: str | None = None) -> RollbackResult:
        snaps = self.list_snapshots()
        if not snaps:
            return RollbackResult(snapshot_id="", errors=["No backup snapshots found."])

        target = None
        if snapshot_id is None:
            # Pick most recent non-rolled-back snapshot, or latest overall
            target = next((s for s in snaps if not s.rolled_back), snaps[0])
        else:
            target = next((s for s in snaps if s.snapshot_id == snapshot_id), None)

        if target is None:
            return RollbackResult(snapshot_id=snapshot_id or "", errors=[f"Snapshot not found: {snapshot_id}"])

        snap_dir = self._snapshot_dir(target.snapshot_id)
        res = RollbackResult(snapshot_id=target.snapshot_id)

        for entry in target.entries:
            orig = Path(entry.original_path)
            try:
                if entry.existed:
                    src = snap_dir / entry.backup_rel
                    if src.is_file():
                        orig.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copy2(src, orig)
                        res.restored_files += 1
                    else:
                        res.errors.append(f"Missing backup file: {src}")
                else:
                    if orig.is_file():
                        orig.unlink()
                        res.deleted_files += 1
            except OSError as exc:
                res.errors.append(f"{orig}: {exc}")

        # Prune empty directories under output_dir (never touch backup_root itself)
        out_dir = Path(target.output_dir) if target.output_dir else None
        if out_dir and out_dir.is_dir():
            for d in sorted(out_dir.rglob("*"), key=lambda p: len(p.parts), reverse=True):
                if d.is_dir() and self.backup_root not in d.parents and d != self.backup_root:
                    try:
                        d.rmdir()
                    except OSError:
                        pass

        # Mark snapshot rolled_back = True
        meta_path = snap_dir / "snapshot.json"
        if meta_path.is_file():
            raw = json.loads(meta_path.read_text(encoding="utf-8"))
            raw["rolled_back"] = True
            meta_path.write_text(json.dumps(raw, indent=2, ensure_ascii=False), encoding="utf-8")

        return res


class SnapshotSession:
    """Tracks files about to be created or overwritten during a patch run."""

    def __init__(self, snapshot_id: str, label: str, output_dir: Path, snap_dir: Path) -> None:
        self.snapshot_id = snapshot_id
        self.label = label
        self.output_dir = output_dir
        self.snap_dir = snap_dir
        self._recorded: set[str] = set()
        self._entries: list[BackupEntry] = []

    def record_before_write(self, target_path: Path) -> None:
        key = str(target_path.resolve())
        if key in self._recorded:
            return
        self._recorded.add(key)

        if target_path.is_file():
            rel = f"files/{len(self._entries):05d}_{target_path.name}"
            dst = self.snap_dir / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(target_path, dst)
            self._entries.append(BackupEntry(original_path=str(target_path), existed=True, backup_rel=rel))
        else:
            self._entries.append(BackupEntry(original_path=str(target_path), existed=False, backup_rel=""))

    def commit(self) -> SnapshotInfo | None:
        if not self._entries:
            shutil.rmtree(self.snap_dir, ignore_errors=True)
            return None

        info = SnapshotInfo(
            snapshot_id=self.snapshot_id,
            created_at=datetime.now(timezone.utc).isoformat(),
            label=self.label,
            output_dir=str(self.output_dir),
            file_count=len(self._entries),
            rolled_back=False,
            entries=self._entries,
        )
        meta = asdict(info)
        (self.snap_dir / "snapshot.json").write_text(
            json.dumps(meta, indent=2, ensure_ascii=False),
            encoding="utf-8",
        )
        return info
