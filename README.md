# Skyrim Armor Tear (`skyrim-armor-tear`)

*엘더스크롤 5: 스카이림(SSE/AE/VR)*에서 피격 시 의상이 점진적으로 파손되는 연출을 구현하기 위한 **오프라인 `.osp`/`.nif` 풀바디 패처**와 **런타임 SKSE 알파 마스크 플러그인(`CommonLibSSE-NG`)** 프로젝트입니다.

## 아키텍처

1. **`patcher/` — 오프라인 의상 분석·풀바디 패처 & 원복 관리자 (Python 3.10+, 무의존성)**
   * **데스크톱 GUI (`Launch_ArmorTear_GUI.bat` / `gui`)**: 경로 자동 감지, 원클릭 스캔·미리보기(Dry-Run)·패치 적용·스냅샷 원복(Rollback) 및 실시간 로그 창 제공
   * **자동 백업 & 원복 (`backup.py` / `backups` / `rollback`)**: 패치 실행 전 변경·생성 대상 파일을 스냅샷(`.armor_tear_backups/<timestamp>`)으로 자동 기록하여 언제든 1클릭 원복 가능
   * **MO2 의상 스캐너 (`scan`)**: `modlist.txt`(구분선 필터 지원)를 읽어 `.osp`, `zap="true"` 슬라이더, 루즈 `.nif` 헤더(`NiAlphaProperty` 유무), `.bsa`, HDT-SMP XML을 자동 분류
   * **BodySlide Zap 해제 패처 (`patch-osp`)**: `.osp` 프로젝트의 `zap="true"` 슬라이더를 중립화한 MO2 오버라이드 폴더 생성 → BodySlide에서 풀바디 메쉬로 재빌드 가능
   * **런타임 매니페스트 생성 (`--manifest`)**: SKSE 플러그인이 읽는 `armor_tear_manifest.json` 생성

2. **`plugin/` — 런타임 SKSE 플러그인 (C++23 / `CommonLibSSE-NG`)**
   * `HitTracker`: `TESHitEvent` / `TESEquipEvent` 후킹 (참격·타격·마법·강공·가드 배율 반영)
   * `DamageStateManager`: 액터/의상 FormID별 내구도 및 파손 단계(0~4) 관리 + **SKSE Cosave 직렬화**
   * `MaskRenderer`: Phase 1 알파 컷아웃 임계값(`NiAlphaProperty::alphaThreshold`) 변조 (기존 시스루/블렌딩 파츠 보존) 및 Phase 2 Community Shaders 3D 볼륨 마스킹 확장 인터페이스

---

## 빠른 시작

### 1) 오프라인 패처 실행 (MO2 의상 스캔 & Zap 해제)

```powershell
cd patcher
$env:PYTHONPATH = "."

# MO2 특정 구분선 아래 의상 스캔 + 매니페스트 생성
py -3.12 -m armor_tear_patcher.cli scan `
  --mods-dir "D:\MO2\SkyrimSE\mods" `
  --modlist "D:\MO2\SkyrimSE\profiles\짬뽕림 툴레드 에드온\modlist.txt" `
  --separator "추가 복장" `
  --manifest "armor_tear_manifest.json"

# BodySlide Zap 슬라이더 비활성화 오버라이드 생성 (dry-run 먼저 확인)
py -3.12 -m armor_tear_patcher.cli patch-osp `
  --mods-dir "D:\MO2\SkyrimSE\mods" `
  --modlist "D:\MO2\SkyrimSE\profiles\짬뽕림 툴레드 에드온\modlist.txt" `
  --separator "추가 복장" `
  --output-dir "D:\MO2\SkyrimSE\mods\ArmorTear_OSP_Output" `
  --dry-run
```

### 2) SKSE 플러그인 빌드 (`CommonLibSSE-NG`)

로컬 빌드 시 Visual Studio 2022 + `vcpkg` (`VCPKG_ROOT` 환경변수) + CMake/Ninja가 필요합니다.
GitHub Actions(`.github/workflows/build.yml`)에서도 푸시 시 자동으로 Windows MSVC 릴리즈 DLL을 빌드합니다.

```powershell
cd plugin
cmake --preset release-msvc
cmake --build --preset release-msvc --config Release
```

---

## 로드맵

- [x] **v0.1**: 오프라인 `.osp`/`.nif` 스캐너, Zap 해제 패처, 매니페스트 생성기, 스냅샷 백업/원복(Rollback), 데스크톱 GUI(`Launch_ArmorTear_GUI.bat`), `CommonLibSSE-NG` SKSE 플러그인 코어
- [x] **Phase 2**: 단독 `.nif` `NiAlphaProperty` 자동 주입(`PyNifly` 연동, 시스루 파츠 보존) 및 비풀바디 바디 교체 + 정점 음수 법선 오프셋(`nif_patcher.py` / `patch-nif`)
- [x] **Phase 3**: Community Shaders 기반 3D 로컬 볼륨 마스킹(`VolumeMaskShader` D3D11 상수 버퍼 `b13` + `ArmorTearVolumeMask.hlsl` 찢김/경계면 어둡게 처리) + 피격 방향별 3D 볼륨 추적 + 매 프레임 액터 월드→로컬 변환 + SKSE Cosave v3 직렬화
- [ ] **Phase 4**: 인게임 수리 루프(대장간/수리 키트/MCM) 및 실기(in-game) 튜닝
