"""Desktop GUI (tkinter/ttk) for Skyrim Armor Tear Patcher & Rollback Manager."""

from __future__ import annotations

import queue
import threading
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, scrolledtext, ttk

from .backup import BackupManager
from .nif_patcher import is_pynifly_available, patch_nif_file
from .osp_patcher import patch_osp_disable_zaps
from .scanner import (
    build_manifest,
    load_mo2_enabled_mods,
    scan_mod_dir,
    summarize_entries,
    write_json,
)


def _detect_default_paths() -> dict[str, str]:
    """Best-effort auto-detection of local MO2 paths for convenience."""
    defaults = {
        "mods_dir": "",
        "modlist": "",
        "separator": "추가 복장",
        "output_dir": "",
    }
    candidates = [
        Path("D:/MO2/SkyrimSE"),
        Path("G:/MO2/SkyrimSE"),
        Path("C:/MO2/SkyrimSE"),
    ]
    for base in candidates:
        mods = base / "mods"
        if mods.is_dir():
            defaults["mods_dir"] = str(mods)
            defaults["output_dir"] = str(mods / "ArmorTear_Output")
            profiles = base / "profiles"
            if profiles.is_dir():
                modlists = sorted(profiles.glob("*/modlist.txt"), key=lambda p: p.stat().st_mtime, reverse=True)
                if modlists:
                    defaults["modlist"] = str(modlists[0])
            break
    return defaults


class ArmorTearGUI:
    def __init__(self, root: tk.Tk) -> None:
        self.root = root
        self.root.title("Skyrim Armor Tear — 오프라인 패처 & 원복 관리자 v0.1")
        self.root.geometry("920x720")
        self.root.minsize(820, 640)

        self._log_queue: queue.Queue[str] = queue.Queue()
        self._busy = False

        defaults = _detect_default_paths()
        self.var_mods_dir = tk.StringVar(value=defaults["mods_dir"])
        self.var_modlist = tk.StringVar(value=defaults["modlist"])
        self.var_separator = tk.StringVar(value=defaults["separator"])
        self.var_output_dir = tk.StringVar(value=defaults["output_dir"])
        self.var_skip_nif = tk.BooleanVar(value=False)

        self.var_stat_total = tk.StringVar(value="-")
        self.var_stat_osp_zap = tk.StringVar(value="-")
        self.var_stat_osp = tk.StringVar(value="-")
        self.var_stat_alpha_ok = tk.StringVar(value="-")
        self.var_stat_alpha_need = tk.StringVar(value="-")
        self.var_stat_smp = tk.StringVar(value="-")

        self._build_ui()
        self._refresh_backups()
        self._poll_log_queue()

    def _build_ui(self) -> None:
        style = ttk.Style()
        if "vista" in style.theme_names():
            style.theme_use("vista")

        main = ttk.Frame(self.root, padding=12)
        main.pack(fill=tk.BOTH, expand=True)

        # 1. Path configuration frame
        cfg_frame = ttk.LabelFrame(main, text="1. MO2 경로 설정", padding=10)
        cfg_frame.pack(fill=tk.X, pady=(0, 8))
        cfg_frame.columnconfigure(1, weight=1)

        self._add_path_row(cfg_frame, 0, "MO2 mods 폴더:", self.var_mods_dir, is_dir=True)
        self._add_path_row(cfg_frame, 1, "modlist.txt (선택):", self.var_modlist, is_dir=False)

        ttk.Label(cfg_frame, text="구분선 필터 (선택):").grid(row=2, column=0, sticky=tk.W, pady=3)
        sep_box = ttk.Frame(cfg_frame)
        sep_box.grid(row=2, column=1, columnspan=2, sticky=tk.EW, pady=3)
        ttk.Entry(sep_box, textvariable=self.var_separator, width=28).pack(side=tk.LEFT)
        ttk.Checkbutton(
            sep_box,
            text="스캔 시 .nif 헤더 검사 생략 (빠른 스캔)",
            variable=self.var_skip_nif,
        ).pack(side=tk.LEFT, padx=(16, 0))

        self._add_path_row(cfg_frame, 3, "패치 출력 폴더:", self.var_output_dir, is_dir=True, on_change=self._refresh_backups)

        # 2. Action buttons
        btn_frame = ttk.Frame(main)
        btn_frame.pack(fill=tk.X, pady=(0, 8))

        self.btn_scan = ttk.Button(btn_frame, text="1. 의상 스캔", command=self._on_scan, width=18)
        self.btn_scan.pack(side=tk.LEFT, padx=(0, 6))

        self.btn_dry = ttk.Button(btn_frame, text="2. 패치 미리보기 (Dry-Run)", command=lambda: self._on_patch(dry_run=True), width=24)
        self.btn_dry.pack(side=tk.LEFT, padx=(0, 6))

        self.btn_apply = ttk.Button(btn_frame, text="3. OSP 패치 적용 (백업)", command=lambda: self._on_patch(dry_run=False), width=21)
        self.btn_apply.pack(side=tk.LEFT, padx=(0, 6))

        self.btn_nif = ttk.Button(btn_frame, text="4. NIF 알파 패치", command=self._on_patch_nif, width=16)
        self.btn_nif.pack(side=tk.LEFT, padx=(0, 6))

        self.btn_rollback = ttk.Button(btn_frame, text="선택 스냅샷 원복", command=self._on_rollback, width=16)
        self.btn_rollback.pack(side=tk.RIGHT)

        self.progress = ttk.Progressbar(btn_frame, mode="indeterminate", length=120)
        self.progress.pack(side=tk.RIGHT, padx=(0, 8))

        # 3. Stats summary bar
        stat_frame = ttk.LabelFrame(main, text="2. 스캔 요약", padding=8)
        stat_frame.pack(fill=tk.X, pady=(0, 8))
        stats = [
            ("스캔 모드", self.var_stat_total),
            ("OSP (Zap 있음)", self.var_stat_osp_zap),
            ("OSP (Zap 없음)", self.var_stat_osp),
            ("NIF 알파 있음", self.var_stat_alpha_ok),
            ("NIF 알파 필요", self.var_stat_alpha_need),
            ("HDT-SMP", self.var_stat_smp),
        ]
        for idx, (label, var) in enumerate(stats):
            stat_frame.columnconfigure(idx, weight=1)
            box = ttk.Frame(stat_frame)
            box.grid(row=0, column=idx, sticky=tk.EW, padx=4)
            ttk.Label(box, text=label, foreground="#555555").pack()
            ttk.Label(box, textvariable=var, font=("Segoe UI", 11, "bold")).pack()

        # 4. Backup / Rollback list
        bk_frame = ttk.LabelFrame(main, text="3. 백업 스냅샷 및 원복 (Rollback)", padding=8)
        bk_frame.pack(fill=tk.BOTH, expand=False, pady=(0, 8))

        cols = ("id", "time", "label", "count", "status")
        self.tree = ttk.Treeview(bk_frame, columns=cols, show="headings", height=5)
        self.tree.heading("id", text="스냅샷 ID")
        self.tree.heading("time", text="생성 시각 (UTC)")
        self.tree.heading("label", text="작업 내용")
        self.tree.heading("count", text="파일 수")
        self.tree.heading("status", text="상태")

        self.tree.column("id", width=170, anchor=tk.W)
        self.tree.column("time", width=180, anchor=tk.W)
        self.tree.column("label", width=260, anchor=tk.W)
        self.tree.column("count", width=70, anchor=tk.CENTER)
        self.tree.column("status", width=90, anchor=tk.CENTER)

        sb = ttk.Scrollbar(bk_frame, orient=tk.VERTICAL, command=self.tree.yview)
        self.tree.configure(yscrollcommand=sb.set)
        self.tree.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        sb.pack(side=tk.LEFT, fill=tk.Y)

        bk_btns = ttk.Frame(bk_frame, padding=(8, 0, 0, 0))
        bk_btns.pack(side=tk.RIGHT, fill=tk.Y)
        ttk.Button(bk_btns, text="목록 새로고침", command=self._refresh_backups, width=14).pack(pady=(0, 6))
        ttk.Button(bk_btns, text="최신 스냅샷 원복", command=lambda: self._on_rollback(latest=True), width=14).pack()

        # 5. Live log console
        log_frame = ttk.LabelFrame(main, text="4. 실행 로그", padding=8)
        log_frame.pack(fill=tk.BOTH, expand=True)

        self.log_text = scrolledtext.ScrolledText(log_frame, height=12, state=tk.DISABLED, font=("Consolas", 9))
        self.log_text.pack(fill=tk.BOTH, expand=True)

    def _add_path_row(
        self,
        parent: ttk.Frame,
        row: int,
        label: str,
        var: tk.StringVar,
        is_dir: bool,
        on_change=None,
    ) -> None:
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky=tk.W, pady=3)
        ttk.Entry(parent, textvariable=var).grid(row=row, column=1, sticky=tk.EW, padx=(6, 6), pady=3)

        def browse() -> None:
            if is_dir:
                chosen = filedialog.askdirectory(initialdir=var.get() or None)
            else:
                chosen = filedialog.askopenfilename(
                    initialdir=str(Path(var.get()).parent) if var.get() else None,
                    filetypes=[("MO2 modlist", "modlist.txt"), ("Text files", "*.txt"), ("All files", "*.*")],
                )
            if chosen:
                var.set(chosen)
                if on_change:
                    on_change()

        ttk.Button(parent, text="찾아보기...", command=browse, width=11).grid(row=row, column=2, pady=3)

    def _log(self, message: str) -> None:
        self._log_queue.put(message)

    def _poll_log_queue(self) -> None:
        while not self._log_queue.empty():
            msg = self._log_queue.get_nowait()
            self.log_text.configure(state=tk.NORMAL)
            self.log_text.insert(tk.END, msg + "\n")
            self.log_text.see(tk.END)
            self.log_text.configure(state=tk.DISABLED)
        self.root.after(100, self._poll_log_queue)

    def _set_busy(self, busy: bool) -> None:
        self._busy = busy
        state = tk.DISABLED if busy else tk.NORMAL
        for btn in (self.btn_scan, self.btn_dry, self.btn_apply, self.btn_nif, self.btn_rollback):
            btn.configure(state=state)
        if busy:
            self.progress.start(12)
        else:
            self.progress.stop()

    def _get_backup_manager(self) -> BackupManager | None:
        out_str = self.var_output_dir.get().strip()
        if not out_str:
            return None
        return BackupManager(Path(out_str) / ".armor_tear_backups")

    def _refresh_backups(self) -> None:
        for item in self.tree.get_children():
            self.tree.delete(item)
        mgr = self._get_backup_manager()
        if mgr is None:
            return
        for snap in mgr.list_snapshots():
            status = "원복 완료" if snap.rolled_back else "적용됨"
            self.tree.insert(
                "",
                tk.END,
                iid=snap.snapshot_id,
                values=(snap.snapshot_id, snap.created_at[:19].replace("T", " "), snap.label, snap.file_count, status),
            )

    def _resolve_target_dirs(self) -> list[Path]:
        mods_dir = Path(self.var_mods_dir.get().strip())
        if not mods_dir.is_dir():
            raise ValueError(f"유효하지 않은 MO2 mods 폴더입니다: {mods_dir}")

        modlist_str = self.var_modlist.get().strip()
        sep_str = self.var_separator.get().strip() or None
        if modlist_str:
            ml_path = Path(modlist_str)
            if not ml_path.is_file():
                raise ValueError(f"modlist.txt를 찾을 수 없습니다: {ml_path}")
            names = load_mo2_enabled_mods(ml_path, separator=sep_str)
            return [mods_dir / n for n in names if (mods_dir / n).is_dir()]
        return sorted([p for p in mods_dir.iterdir() if p.is_dir()])

    def _run_async(self, worker) -> None:
        if self._busy:
            return
        self._set_busy(True)

        def runner() -> None:
            try:
                worker()
            except Exception as exc:  # noqa: BLE001
                self._log(f"[오류] {exc}")
                self.root.after(0, lambda: messagebox.showerror("오류", str(exc)))
            finally:
                self.root.after(0, lambda: self._set_busy(False))
                self.root.after(0, self._refresh_backups)

        threading.Thread(target=runner, daemon=True).start()

    def _on_scan(self) -> None:
        def work() -> None:
            dirs = self._resolve_target_dirs()
            skip_nif = self.var_skip_nif.get()
            self._log(f"=== 스캔 시작: 대상 모드 {len(dirs)}개 (NIF 검사={'OFF' if skip_nif else 'ON'}) ===")
            entries = [scan_mod_dir(d, inspect_nifs=not skip_nif) for d in dirs]
            report = summarize_entries(entries)
            s = report["summary"]

            def update_stats() -> None:
                self.var_stat_total.set(str(s["total"]))
                self.var_stat_osp_zap.set(str(s["osp_with_zap"]))
                self.var_stat_osp.set(str(s["osp_no_zap"]))
                self.var_stat_alpha_ok.set(str(s["nifs_with_alpha"]) if not skip_nif else "생략")
                self.var_stat_alpha_need.set(str(s["nifs_needing_alpha"]) if not skip_nif else "생략")
                self.var_stat_smp.set(str(s["has_hdt_smp"]))

            self.root.after(0, update_stats)
            self._log(
                f"스캔 완료: 총 {s['total']}개 | OSP+Zap={s['osp_with_zap']} | OSP={s['osp_no_zap']} | "
                f"루즈NIF={s['loose_nif_only']} | HDT-SMP={s['has_hdt_smp']}"
            )
            if not skip_nif:
                self._log(
                    f"  NIF 헤더 분석({s['total_nifs']}개): NiAlpha 있음={s['nifs_with_alpha']} / 필요={s['nifs_needing_alpha']}"
                )

        self._run_async(work)

    def _on_patch(self, dry_run: bool) -> None:
        out_str = self.var_output_dir.get().strip()
        if not out_str:
            messagebox.showwarning("경로 필요", "패치 출력 폴더를 지정해 주세요.")
            return

        if not dry_run:
            ok = messagebox.askyesno(
                "패치 적용 확인",
                f"아래 폴더에 Zap 해제 .osp 및 런타임 매니페스트를 생성합니다.\n"
                f"원본 모드는 건드리지 않으며, 변경 전 자동 백업 스냅샷이 생성됩니다.\n\n"
                f"출력 폴더: {out_str}\n\n계속할까요?",
            )
            if not ok:
                return

        def work() -> None:
            dirs = self._resolve_target_dirs()
            out_dir = Path(out_str)
            slider_out = out_dir / "CalienteTools" / "BodySlide" / "SliderSets"
            manifest_out = out_dir / "SKSE" / "Plugins" / "SkyrimArmorTear" / "armor_tear_manifest.json"

            mode_label = "DRY-RUN" if dry_run else "APPLY"
            self._log(f"=== [{mode_label}] 풀바디 OSP 패치 + 매니페스트 생성 시작 ({len(dirs)}개 모드) ===")

            session = None
            if not dry_run:
                mgr = BackupManager(out_dir / ".armor_tear_backups")
                session = mgr.begin_snapshot(label=f"OSP Zap 해제 + 매니페스트 ({len(dirs)} mods)", output_dir=out_dir)

            patched_osps = 0
            total_zaps = 0
            entries = []
            for d in dirs:
                entries.append(scan_mod_dir(d, inspect_nifs=not self.var_skip_nif.get()))
                for osp in d.rglob("*.osp"):
                    res = patch_osp_disable_zaps(osp, slider_out, dry_run=dry_run, snapshot=session)
                    if res.modified:
                        patched_osps += 1
                        total_zaps += res.zaps_disabled

            manifest = build_manifest(entries)
            if not dry_run:
                if session is not None:
                    session.record_before_write(manifest_out)
                write_json(manifest_out, manifest)
                snap_info = session.commit() if session is not None else None
                if snap_info:
                    self._log(f"[백업 완료] 스냅샷 ID: {snap_info.snapshot_id} (추적 파일 {snap_info.file_count}개)")

            self._log(
                f"[{mode_label}] 완료: .osp {patched_osps}개 패치 (Zap {total_zaps}개 중립화), "
                f"매니페스트 플러그인 {manifest['supported_plugin_count']}개 등록"
            )
            if not dry_run:
                self._log(f"출력 경로: {out_dir}")

        self._run_async(work)

    def _on_patch_nif(self) -> None:
        out_str = self.var_output_dir.get().strip()
        if not out_str:
            messagebox.showwarning("경로 필요", "패치 출력 폴더를 지정해 주세요.")
            return

        has_pynifly = is_pynifly_available()
        if not has_pynifly:
            messagebox.showinfo(
                "PyNifly 미설치 (계획 모드)",
                "현재 Python 환경에 PyNifly가 없어 바이너리 .nif 직접 수정 대신\n"
                "NiAlphaProperty 주입 대상 .nif 목록을 점검(plan_only)합니다.\n\n"
                "실제 .nif 패치를 실행하려면 PyNifly 설치 후 다시 눌러주세요.",
            )

        def work() -> None:
            dirs = self._resolve_target_dirs()
            out_dir = Path(out_str)
            session = None
            if has_pynifly:
                mgr = BackupManager(out_dir / ".armor_tear_backups")
                session = mgr.begin_snapshot(label=f"NIF 알파 패치 ({len(dirs)} mods)", output_dir=out_dir)

            total = 0
            patched = 0
            needs = 0
            sheer = 0
            self._log(f"=== Phase 2 NIF 알파 패치 시작 (backend={'pynifly' if has_pynifly else 'plan_only'}) ===")
            for d in dirs:
                for nif in d.rglob("*.nif"):
                    rel = nif.relative_to(d)
                    res = patch_nif_file(nif, out_dir / rel, dry_run=not has_pynifly, snapshot=session)
                    total += 1
                    if res.modified:
                        patched += 1
                        sheer += res.sheer_preserved
                    elif res.backend == "plan_only" and res.notes and "Needs NiAlphaProperty" in res.notes[0]:
                        needs += 1

            if session is not None:
                snap = session.commit()
                if snap:
                    self._log(f"[백업 완료] 스냅샷 ID: {snap.snapshot_id} (파일 {snap.file_count}개)")

            if has_pynifly:
                self._log(f"NIF 패치 완료: 총 {total}개 중 {patched}개 수정 (시스루 보존 {sheer}개)")
            else:
                self._log(f"NIF 점검 완료: 총 {total}개 중 NiAlphaProperty 주입 필요 {needs}개 (PyNifly 설치 시 자동 주입)")

        self._run_async(work)

    def _on_rollback(self, latest: bool = False) -> None:
        mgr = self._get_backup_manager()
        if mgr is None:
            messagebox.showwarning("경로 필요", "패치 출력 폴더가 설정되어 있지 않습니다.")
            return

        snap_id: str | None = None
        if not latest:
            sel = self.tree.selection()
            if not sel:
                messagebox.showinfo("선택 필요", "원복할 백업 스냅샷을 목록에서 선택해 주세요.")
                return
            snap_id = sel[0]

        desc = "가장 최근 스냅샷" if latest else f"스냅샷 [{snap_id}]"
        if not messagebox.askyesno("원복 확인", f"{desc} 기준으로 패치 파일을 원복할까요?"):
            return

        def work() -> None:
            self._log(f"=== 원복 시작 ({desc}) ===")
            res = mgr.rollback(snapshot_id=snap_id)
            if res.errors:
                for err in res.errors:
                    self._log(f"  [경고] {err}")
            self._log(
                f"원복 완료 [{res.snapshot_id}]: 원본 복구 {res.restored_files}개 / 생성 파일 삭제 {res.deleted_files}개"
            )

        self._run_async(work)


def launch_gui() -> int:
    root = tk.Tk()
    ArmorTearGUI(root)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(launch_gui())
