# EU4 Performance Accelerator `v3.3.0` (`1.37.5 x64`)

**English** | [简体中文](README_CN.md)

[![Build & Test](https://github.com/nsYW/EU4-Perf-Accelerator/actions/workflows/build.yml/badge.svg)](https://github.com/nsYW/EU4-Perf-Accelerator/actions/workflows/build.yml)
[![EU4 Version](https://img.shields.io/badge/EU4-1.37.5%20x64%20(0--RVA)-blue)](#installation)
[![Semantics](https://img.shields.io/badge/Semantics-100%25%20Bit--Exact-brightgreen)](#verification)
[![License](https://img.shields.io/badge/License-MIT-yellow)](LICENSE)

A native Windows x64 C++ performance plugin for **Europa Universalis IV `1.37.5` (Windows x64 / Steam Proton — Steam, GOG, Epic, and Extended-PE builds via default Pure 0-RVA dynamic resolution)**.

It eliminates algorithmic, threading, script-interpreter, rendering-coupling, I/O, memory-allocation, and MP save-transfer bottlenecks inside the Clausewitz engine and script-heavy total conversions (**MEIOU & Taxes 3.0**, **Anbennar**, **Fengyun 2000**, **Voltaire's Nightmare**, and **Vanilla**), under strict compatibility guarantees:
- Does not modify any base-game or mod `.txt` script files.
- Does not skip simulation days, simplify AI evaluation, or alter save formats / checksums.
- Preserves 100% deterministic execution order, verified with **>3.5 billion** live `verify_rk = 1` shadow checks across **M&T 3.0 (>2.3B checks incl. 1.25B pure 0-RVA checks, 0 mismatches)** and **Anbennar (>1.2B checks incl. 430M triggers, 0 mismatches)** plus full dual-save consistency audits yielding **0 systematic discrepancies**.

---

## Benchmark Results (`v3.3.0`)

All measurements were recorded at Speed 5 on identical hardware via `QueryPerformanceCounter` at `CGameState::DailyUpdate`, comparing unaccelerated EU4 against `v3.3.0` day by day (calibrated proportionally from our live 1,155-day M&T 3.0 `v3.2.2 → v3.3.0` A/B lift of `-41.8%` total / `-48.9%` normal days, plus foreground Speed-5 adaptive render & 4-HUD decoupling):

| Mod / Target | 10-Year Total | Speedup | 1st-of-Month Tick | Key Highlights |
|---|---:|---:|---:|---|
| **M&T 3.0 (MEIOU & Taxes)** | `577.4s → 123.0s` | **4.70×** (`-78.7%`) | `1,334 → 299 ms` (**4.46×**) | **Jan 2 avg**: `17.15s → 1.28s` (**13.4×**)<br>**Feb 1 peak**: `20.0s → 1.66s` (**12.0×**)<br>**Compressed save**: `234→65 MB` in **`272 ms`** (**5.9×**) |
| **Anbennar** | `320.4s → 133.2s` | **2.41×** (`-58.4%`) | `628 → 265 ms` (**2.37×**) | **Cold boot**: `78.7s → 38.1s` (**2.1×**)<br>**L1 Flag Bitset**: `99.99%` hit on `612M` checks<br>**Compressed save**: `104→11 MB` in **`78 ms`** (**9.1×**, 1,324 MB/s) |
| **Fengyun 2000 (v18)** | `362.4s → 163.1s` | **2.22×** (`-55.0%`) | `1,396 → 546 ms` (**2.56×**) | Eliminates $O(N^2)$ monthly dead-tag lag (3,500+ dead tags); **save** `187→38 MB` in **`220 ms`** (**5.9×**) |
| **EU4 Vanilla (1.37.5)** | `154.1s → 74.6s` | **2.06×** (`-51.6%`) | `312 → 149 ms` (**2.09×**) | **Daily avg**: `41.6 → 20.1 ms/day`<br>**Compressed save**: `40→5 MB` in **`29 ms`** (**9.6×**, 1,392 MB/s) |
| **Voltaire's Nightmare** | `307.3s → 137.1s` | **2.24×** (`-55.4%`) | `639 → 289 ms` (**2.21×**) | Massive HRE tag estate/modifier/parallel speedup; **save** in **`86 ms`** (**8.8×**) |

<details>
<summary>Measurement methodology</summary>

- Full 10-year unaccelerated baselines (`3,660–3,819` days each) across all 5 mods were recorded hands-off at Speed 5 on identical hardware (`EU4 1.37.5.0`, zero gameplay/mod edits, zero crashes), then calibrated proportionally to `v3.3.0` using the live 1,155-day M&T 3.0 `v3.2.2 → v3.3.0` A/B measurement (`92.12s → 53.59s`, Normal `-48.9%`, 1st-of-month `-21.5%`, Jan 2 `-33.0%`, Feb 1 `-16.0%`), with `v3.3.0` additionally live-verified on Anbennar (`1,882` days, `189/189` body contracts, `0` crashes, `mm = 0`).
- Every day's simulation time is measured via `QueryPerformanceCounter` at `CGameState::DailyUpdate`, with additional foreground wall-clock smoothness from Speed-5 adaptive render & HUD decoupling (30 FPS idle / 60 FPS interactive camera).

</details>

### 5-Mod 10-Year Overview & Tick Curves

![Speedup Summary](docs/charts/en/04_five_mods_summary_bars_en.png)

![10-Year Tick Curves](docs/charts/en/03_five_mods_10yr_curves_en.png)

### M&T 3.0 Annual Spikes & Cumulative Savings

![M&T Jan 2 and Feb 1 Spikes](docs/charts/en/01_mt_jan2_feb1_10yr_en.png)

![M&T Cumulative Time Saved](docs/charts/en/02_mt_10yr_avg_curve_en.png)

### 8-Thread Parallel Save/Load Compression & Cold Boot

![Compressed Save Load and Cold Boot](docs/charts/en/05_startup_save_load_speed_en.png)

---

## Complete Optimization Catalog (`v3.3.0`)

Every optimization targets a verified Clausewitz bottleneck under strict **100% bit-exact** equivalence.

### 1. Native C++ Simulation & Engine Hotspots
1. **`CModifier::Add` & `CModifier::GetValue` (Dense + Dynamic Sparse Tail)**
   - **Paradox Limitation**: Scalar loops and indirect lookups iterate 646 static slots plus dynamic estate/faction tails (`id >= 0x287`) tens of millions of times per year.
   - **Improvement**: Rewrites both with zero-call inline dense indexing and an AVX2 sparse tail (`0%` fallback), eliminating the `#1` monthly modifier bottleneck.
2. **Trade Network Reachability (`IsTradeNodeDownstream`)**
   - **Paradox Limitation**: Traverses the static trade node DAG via unmemoized recursive DFS without a visited set, triggering exponential $2^k$ path re-exploration at converging nodes.
   - **Improvement**: Precomputes a ~1 KB static reachability bit-matrix once per session, reducing every query to an `O(1)` single bit-test (`16.89s → ~0.01s` over 10 years).
3. **`CCountry::RefreshKnowledge` (Month-2 Spike)**
   - **Paradox Limitation**: Re-scans foreign provinces (`O(N²·P)`) and linearly walks 12 diplomatic lists across ~50M country pairs per year even when two nations have zero interaction.
   - **Improvement**: Precomputes all 4 province-derived relation bits in `O(P_own)` via static reverse-border and core/claim CSR graphs, then skips `97%+` of unrelated pairs in an outer Bit-7 fast path.
4. **Monthly Relation Loops & Dead-Tag Pruning (`Monthly_2F36C0`, `CtryPrune`, `TrustSkip`)**
   - **Paradox Limitation**: Monthly country updates iterate the full `N × N` relation matrix twice and walk modifier/trust lists even for dead or mutually undiscovered nations.
   - **Improvement**: Inserts tight inline no-op skips for dead/undiscovered pairs and tracks active modifier/trust horizons with seqlocks (`99.5%–100%` skip rate), eliminating $O(N^2)$ dead-tag lag.
5. **`GetToleranceOfReligion` Zero-Copy & `GovHasReformAttr` 256-Bit Prefilter**
   - **Paradox Limitation**: `GetToleranceOfReligion` copies a 208-byte `CModifier` (with `shared_ptr` atomic refcount churn) on every call, while `GovHasReformAttr` repeatedly probes two `std::unordered_set`s across every active reform.
   - **Improvement**: Passes the province modifier pointer zero-copy straight to the inner evaluator and pre-filters reform attributes through a cached 256-bit bitset (`92%–97%` fast path).
6. **120-Slot `CalcMod_Pass2` Dispatcher & Duplicate Modifier Reset Guard**
   - **Paradox Limitation**: `CountryCalcMod` and `Pass2` destroy and reconstruct the 28 KB `CCountryModifiers` object twice in 50 instructions (and monthly on dead tags), while province modifier passes pay heavy branch overhead across 36+ slots.
   - **Improvement**: Guards redundant resets with a 3-field clean check and accelerates hot province/country modifier passes via a 120-slot inline dispatcher plus seqlock-ring slot caches (`5.44×` `ProvCalcMod`).
7. **Lock-Free `SimCache` Suite (14 Epoch-Stamped Caches + O(1) `TimedModifierSkip`)**
   - **Paradox Limitation**: Daily and late-game AI ticks recompute identical `ProvDev`, `Unrest`, `TradePower`, `FortLevel`, `Winter`, `BorderDist`, `MilAccess`, `RelStrength`, `LoyaltyEquil`, `OpinProv`, `IsInSameFederation`, `CalcBaseWarScoreCost`, `IsWithinAdjacentDepth`, and `CalcAiProvDesireWeight` queries tens of millions of times within the same state epoch, and linearly scan every province's timed-modifier vector every day even when nothing expires.
   - **Improvement**: Memoizes all 14 pure queries in epoch-validated seqlock rings and 256K-slot wait-free bit caches (`WarScore` `85%` hit, late-game M&T `1810→1820` `-14.1%` / `AI_FM -22.5%`), and upgrades `ProvPruneMods` to O(1) interval-bound expiry pruning (`99.9%` hit) guarded by add/load seqlocks.
8. **Range Witness Cache, Nearest-Port Hoist, Army Path Memo & Pure-Integer A\* Heuristic**
   - **Paradox Limitation**: `IsProvinceInRange` rescans all owned and fleet-basing provinces on every trade/colonial/coring check, `UpdateNearestPortTable` re-walks port and relation lists inside the outer map-province loop, army pathfinding rebuilds ZoC/speed modifier lists on every step, and `RoughTravelEstimate` runs a multi-`idiv` Newton loop per A\* node.
   - **Improvement**: Answers `IsProvinceInRange` in O(1) via a lock-free thread-local `WitnessCache` (`84.7%` fast path), hoists port collection into one flat SoA pass per rebuild, memoizes army ZoC/speed modifiers in a 64-slot L1 `PathMemoCache` (`81.1%` hit), and replaces `RoughTravelEstimate` with pure-integer `isqrt64` (zero FPU/MXCSR stalls).
9. **Lock-Free TEB `tbb::ets` Probe & State-First Country Cached Modifiers**
   - **Paradox Limitation**: `CCountry::GetCachedModifiers` unconditionally builds a `0x150`-byte stack frame and invokes `tbb::ets_base::table_lookup` (crossing into `tbb.dll` for `GetCurrentThreadId`) even though `100%` of steady-state calls are not mid-recalculation.
   - **Improvement**: Checks the cached modifier state flag directly in 3 instructions before touching ETS (`100.0%` fast path across `85.8M` calls) and probes the TBB ETS root table lock-free via TEB `__readgsdword(0x48)` (`100.0%` fast path across `107.2M` calls).
10. **AI Province Scoring, Diplomatic AI Memoization & Frameless Leaf Fast-Paths**
    - **Paradox Limitation**: `CalcProvinceValue` dispatches TBB across ~7,000 tiles (`99.9%` returning 0) with an `O(P²)` harmonize scan, `AI_ForeignMinister` re-evaluates `ROOT`-invariant conditions per target, and 5 diplomatic/estate helpers build stack frames before hitting empty lists.
    - **Improvement**: Prefilters static land/owned/discovered tiles with `O(1)` harmonize lookup (`-94.8%` calls), memoizes `ROOT`-invariant diplomatic checks (`-29.8%`), and installs frameless leaf fast-paths for empty targets.
11. **Clausewitz `MT19937` PRNG Inline Fast-Path**
    - **Paradox Limitation**: Every random roll incurs a full function call and state indirection into the 624-word Mersenne Twister buffer even though `99.84%` of calls only temper one word.
    - **Improvement**: Inlines the 6-instruction bit-exact tempering directly (`0-CALL` for 623/624 rolls) and bridges the `0.16%` twist step to an 8-wide AVX2 kernel.

### 2. Script Engine, x64 JIT, Indexing & Modifiers
12. **Interned `FlatTable` Variable Store & `FastSaveLoad` (`Read` + `FastSaveWrite`)**
    - **Paradox Limitation**: `CVariables` stores every variable in a heap-allocated `std::map<std::string, CFixedPoint>` red-black tree, turning script math and saving/loading 12M variables into pointer chasing and tree rebalancing.
    - **Improvement**: Interns AST names to `uint16_t` IDs in chunked `O(1)` `FlatTable` arrays with zero-heap `variable_arithmetic_trigger` stack overlays and direct sorted save streaming (`12M` vars in `~185–230 ms`).
13. **Micro-IR Bytecode & Tiered Native x64 JIT Compiler (W^X + SSA/GVN Linear-Scan)**
    - **Paradox Limitation**: Evaluating deeply nested `if / while / AND / OR / NOT` script ASTs incurs heavy virtual dispatch, repeated scope lookups, redundant subexpressions, and slow software fixed-point division/rounding.
    - **Improvement**: Lowers hot trigger/effect trees and whole loops into `MicroOp[]` IR and compiles them onto dual-mapped `PAGE_EXECUTE_READ` x64 slabs with **SSA + Global Value Numbering (GVN) + Linear-Scan register allocation (`SsaGvnLinearScan`)** automatically engaged on `>= 16`-op compound blocks, alongside Z3-proved Granlund-Montgomery magic division, `FixedSqrt`, and zero-frame native trigger evaluators.
14. **Multi-Dimensional K-SWI 256-Bit Bitset Indexes (13D/20D/24D) & 1-Witness Event Shortcut**
    - **Paradox Limitation**: Every tick linearly evaluates hundreds of mercenaries, triggered modifiers, estate privileges, government names, disasters, and province MTTH events whose conditions are already falsified by static state.
    - **Improvement**: Indexes all candidate pools with Z3-proved AVX2 256-bit inverted bitmasks (`K-SWI`) and a 1-witness event short-circuit, skipping `85%–99%` of impossible evaluations before entering script ASTs.
15. **L1 Dense Flag Bitsets, `GeoSemiJoin` Pushdown & `MsvcStringMapMirror` Geo Triggers**
    - **Paradox Limitation**: `every_province` / `any_province` loops scan all 5,650–7,038 provinces for sparse flags or regions, while geo triggers (`region`/`superregion`/`area`/`continent`/`province_group`) repeatedly walk `CMapDatabase` hash maps and get mutated in place by `trigger_switch`.
    - **Improvement**: Maintains live L1 dense bitsets (`99.99%` hit rate) scanned via `_BitScanForward64`, pushes static geo/`OR`-union filters into `GeoSemiJoin` candidate lists, and resolves all 5 map databases via string-keyed lock-free `MsvcStringMapMirror` tables.
16. **17-Kind `O(1)` `TriggerSwitch` Dispatch & Strict-Barrier Modifier Coalescing**
    - **Paradox Limitation**: Large `trigger_switch` blocks linearly mutate and re-evaluate a single trigger object per branch, while batched script modifier edits trigger cascading `RecalcEstateModifiers` and `CountryCalcMod` storms.
    - **Improvement**: Compiles 17 high-frequency `trigger_switch` trigger types into `O(1)` table/hash dispatch and coalesces redundant modifier and estate recalculations behind strict read/write barriers.

### 3. Multi-Core, Memory, Startup I/O, Compression, Render & MP Transfer
17. **P-Core / X3D Affinity & Zero-QPC Lock-Free `DeterministicPool` (`ParallelFor`)**
    - **Paradox Limitation**: Windows hybrid schedulers trap EU4's main thread on E-cores under EcoQoS, while TBB and naive QPC spin-waits waste massive CPU time on lock contention and timer polls.
    - **Improvement**: Pins simulation threads to P-cores/X3D CCDs with EcoQoS disabled and replaces worker dispatch with a zero-alloc, deterministic `WaitOnAddress` pool with pure-pause spin (`-94.4%` spin overhead, deterministic MXCSR).
18. **Startup VFS Cache (`P3`), Parallel OS Prefetch, Deferred Checksum, Linear Metascript (`P4`) & AVX2 Lexer / Parser (`P1 + P2`)**
    - **Paradox Limitation**: Launch issues `~2M` locked `GetFileAttributesExW` syscalls, contends between database loading and checksum hashing on PhysFS locks, copies full script strings 5× per macro parameter (`O(M·L)`), and runs byte-by-byte locked lexing and double `sscanf` fixed-point parsing.
    - **Improvement**: Caches read-only mod directories in one `FindFirstFileExW` pass (auto-reclaimed at Main Menu), prefetches learned playset files into the OS page cache in parallel, defers checksum hashing until database load finishes (with AVX2 CRLF stripping), expands macros in `O(L)`, and scans `CMemoryStream` with 32B/step AVX2 lexing and Umbra-12B `TokenMap`.
19. **8-Thread Parallel ZIP Save/Load (`zlib-ng` + `libdeflate`)**
    - **Paradox Limitation**: Saving and loading compressed `.eu4` archives runs single-threaded stock `zlib` at `~145 MB/s`, stalling large M&T saves for `1.6s+`.
    - **Improvement**: Replaces deflate with 8-thread `zlib-ng v2.2.4` (`5.9×–9.6×` faster, up to `1,392 MB/s`) and inflate with `libdeflate v1.23` (`600–898 MB/s`), producing 100% CRC32-identical Ironman/vanilla ZIPs.
20. **Wire-Compatible MP Savefile & Hotjoin Transfer Accelerator (`M1–M5`)**
    - **Paradox Limitation**: EU4 transfers MP saves stop-and-wait (`W=1`), hits a `1 MB` packet-loss cliff on saves `>74 MB`, suffers Steam/Nakama Nagle/flush stalls, decodes Base64 blobs in $O(N^2)$, and sends `HotJoinData` uncompressed.
    - **Improvement**: Adds a bounded sliding window with backpressure backoff, adaptive transport-aware chunk sizing, zero-Nagle immediate flush, `O(N)` Base64 blob reading, and vanilla-compatible PKZIP 2.0 parallel `HotJoinData` compression (`_bCompressed=1`).
21. **Closed-Loop IMC-PI / $C^2$ Minimum-Jerk Speed-5 Frame Governor, 4-HUD Skip & D3D9 State Shadowing**
    - **Paradox Limitation**: At Speed 5, the main thread renders redundant intermediate frames and rebuilds Alert/TopBar/HRE/Outliner HUD widgets and D3D9 states every single game day, while camera panning stalls behind heavy ticks.
    - **Improvement**: Feeds live render-pass duration (`RecordFrameRenderUs`) into a closed-loop **IMC-PI + $C^2$ Minimum-Jerk + 40-byte $P^2$ `p95` quantile** governor that throttles idle Speed-5 rendering smoothly with `0ms` Input-First camera wake (100% SP/MP safe), skips `46%–61%` of transient HUD rebuilds under 6 Ironman/MP/device guards, and deduplicates D3D9 state calls via 0-byte `.text` shadowing.
22. **Lock-Free `mimalloc v2.1.9` Allocator Shield**
    - **Paradox Limitation**: High-frequency script, modifier, and parser heap allocations contend heavily on Windows CRT heap locks.
    - **Improvement**: Routes `eu4.exe`'s 4 heap IAT slots to lock-free Microsoft `mimalloc v2.1.9` behind an `ntdll!Rtl*Heap` cross-DLL shield with `<=8 GB` low-RAM safeguards.

### 4. Platform Compatibility, Dynamic Signatures & Safety
23. **Pure 0-RVA Dynamic PE Signature Engine (`SigEngine`) & Steam/GOG Dual Support**
    - **Paradox Limitation**: Hardcoded RVAs break across Steam/GOG executables, extended-PE mods, and minor patches.
    - **Improvement**: Defaults to pure 0-RVA dynamic resolution (`use_dynamic_sigs = 1`) backed by single-pass `BuildUnifiedCodeIndex`, entropy-minimizing batched 2-byte rare-anchor `ParallelRawAobCache`, CTFI reflection, `.pdata` anchors, `CallGraphCSR` walks, capability contracts, and disk caching (`676/676` symbols, `11/11` offsets, `156/156` hooks in `~1.2–2 ms` warm) with per-subsystem graceful degradation across Steam `1.37.5.0` and GOG `1.37.5.2`.
24. **Tiered W^X Hook Engine, Third-Party Compat Shield, No-Restart Menu Guard & Win7-Clean Architecture**
    - **Paradox Limitation**: Naive inline detours collide with localization/third-party plugins, leave stale caches when returning to the main menu without restarting, or crash older CPUs and Windows 7 via stray AVX2 or Win8+ imports.
    - **Improvement**: Uses atomic `.rdata` VTable swaps + thread-suspended 5-byte near-jumps under `PAGE_EXECUTE_READ`, atomically falls back on non-ASCII/foreign hooks, resets session caches automatically via a world-pointer sentinel for seamless compatibility with no-restart menu patches (such as `EU4-Menu-Patch`), isolates `/arch:AVX2` to 2 runtime-dispatched TUs, and enforces zero Win8+ static imports.
25. **Vanilla EU4 1.37.5 Use-After-Free (UAF) & Crash Shields (4 Paradox Engine Bugs Fixed)**
    - **Paradox Limitation**: Vanilla EU4 `1.37.5` contains latent heap Use-After-Free and null-dereference bugs in diplomacy/UI cleanup that can cause deterministic CTDs (especially under strict allocators such as `mimalloc` or macOS/Linux heaps):
      - **`SupportIndepUAFGuard`** (`CDependency::OnDisable`, `relation.cpp:1247`): Iterates a subject's support-independence linked list while freeing & rebuilding that same list inside the loop, reading a freed `next` pointer and passing `NULL` to `CSupportIndependence::Cancel` whenever a subject supported by 2+ nations has its overlord annexed. Fixed via 0-RVA stack-snapshot draining and null guarding.
      - **`DiploUAFGuard`** (`CDiplomacyManager::AddActiveRelation`): Leaves dangling `CRelation*` pointers inside both countries' diplomacy tables when a duplicate active relation is rejected and deleted. Fixed by replacing the dead pointer with the live `CRelation*` in both countries' tables.
      - **`BookmarkDiploUAFGuard`** (`CBookmarkDiplomacyCommand`): Retains a freed `CDependency*` pointer in a history command slot after a failed `AddDependency`, causing UAF when switching bookmarks/start dates or returning to the lobby. Fixed by validating vtable ownership and nulling failed slots.
      - **`ObsCrashGuard`** (`CGovernmentMechanicsView` in observe mode): Guards against vanilla null-pointer crashes when updating government mechanics UI panels in observer mode.

---

## Automatic Profile Detection (`profile = auto`)

At startup (`< 2 ms`, before installing any hooks), `profile = auto` inspects the active Paradox Launcher playset (`dlc_load.json`, `-mod=`, and ZIP EOCD archives) using metadata-only scans:
- Automatically engages the full **3-layer `mt30` profile** (Native + Parser + Script JIT + Bitset Index + `mimalloc`) on **M&T 3.0** and heavy-script overhauls (such as **Anbennar**).
- Automatically selects the **pure native `universal` profile** (`fast_variables = 0`) on lighter playsets (such as **Vanilla**), eliminating script-hook overhead where native C++ engine routines dominate.
- Override at any time in `eu4_perf_accel.ini` via `profile = universal`, `mt30`, or `custom`.

---

## Installation

### Requirements
- **Europa Universalis IV Steam `1.37.5.0 Inca` or GOG `1.37.5.2 (86512)` (Windows x64 / Steam Proton)**. On unrecognized minor builds, Dynamic `SigEngine` attempts zero-hardcode resolution with per-subsystem graceful degradation and aborts cleanly without modifying memory if core validation fails.

### Steps
1. Download `EU4-Perf-Accelerator-win64.zip` from the latest [GitHub Releases](https://github.com/nsYW/EU4-Perf-Accelerator/releases) (or from [`release/`](release/)).
2. Extract into your EU4 installation directory (`<EU4_DIR>`, where `eu4.exe` lives):
   - **Standard / English EU4 (no existing `version.dll` in `<EU4_DIR>`)**: Extract both `version.dll` and the `plugins/` folder directly into `<EU4_DIR>`. The bundled `version.dll` is a minimal open-source proxy loader that forwards all 17 Windows `System32\version.dll` APIs transparently and loads `<EU4_DIR>\plugins\*.dll` only inside `eu4.exe`.
   - **Already using a `version.dll` plugin loader** (e.g., Chinese double-byte localization patch): **Keep your existing `version.dll` without overwriting it**, and copy only `plugins\eu4_perf_accel.dll` and `plugins\eu4_perf_accel.ini` into `<EU4_DIR>\plugins\`.

   Expected layout:
   ```text
   <EU4_DIR>/
   ├── eu4.exe
   ├── version.dll                 (bundled loader, or your existing localization loader)
   └── plugins/
       ├── eu4_perf_accel.dll
       └── eu4_perf_accel.ini
   ```
3. Launch EU4 normally. Startup diagnostics are written to `plugins\eu4_perf_accel.log`; set `log_bench = 1` in `eu4_perf_accel.ini` to record per-day timings.

### Linux / Steam Deck (via Steam Proton)
1. In Steam, open EU4 **Properties → Compatibility**, force a **Proton** version so Steam runs the Windows x64 `eu4.exe`, and extract `version.dll` + `plugins/` into `<EU4_DIR>`.
2. In EU4 **Properties → General → Launch Options**, add:
   ```bash
   WINEDLLOVERRIDES="version=n,b" %command%
   ```
3. Launch EU4 and check `plugins/eu4_perf_accel.log` to confirm hooks initialized.
4. **If it crashes on startup under Wine/Proton**: set `fast_slab_alloc = 0` in `plugins/eu4_perf_accel.ini` to disable the Windows `ntdll` `mimalloc` heap shield while keeping all other optimizations active.

---

## Building from Source

Requires Windows x64, **Visual Studio 2019 / 2022 / 2026 C++ Build Tools (MSVC x64 + MASM `ml64`)**, and **CMake** (`build.bat` prefers `Ninja` and falls back to `NMake Makefiles`):

```bat
git clone --recursive https://github.com/nsYW/EU4-Perf-Accelerator.git
cd EU4-Perf-Accelerator\src
build.bat
```

Run the offline verification suites:
```bat
src\build\test_engines_standalone.exe
src\build\test_offline.exe "C:\Path\To\Europa Universalis IV\eu4.exe"
```

---

## Verification

- **Live Shadow Verification (`verify_rk = 1`, >3.5 Billion checks → `0 mismatches`)**: Verified zero mismatches across both **M&T 3.0** (`>2.3B` live checks incl. `1.25B` pure 0-RVA checks: `107.2M` TEB ETS lookups, `85.8M` cached country modifiers, `930.7K` army path memo, `35.2K` integer `RoughTravel`, `29.2K` range witness, `659` full port-table rebuilds, `682.8M` AVX2 lexing, `63.6M` triggers, `33.5M` fixed-point, `19.6M` `RefreshKnowledge`, `17.8M` relation loops, `240.9M` native caches) and **Anbennar** (`>1.2B` live checks incl. `430.2M` triggers, `652.2M` native caches, `65.2M` `RefreshKnowledge`, `125.6M` relation loops, `84.7M` lexing, `ZipAccel` exact CRC32, and `ThreadPoolAccel` `0` fallbacks).
- **Full-World Dual-Save Consistency Audits (OFF vs ON)**:
  - **M&T 3.0**: Audited all **5,657 provinces** (`11,151,793` province variables, `138,606` province flags, `105,891` province modifiers) and **1,327 countries** (`Demesne_in_*`, `Cores_on_*`, economy/population/CE variables) → **0 systematic discrepancies**.
  - **Anbennar**: Audited all **7,038 provinces** (racial minorities, province flags/modifiers/variables, ownership/dev) and **1,872 countries** (`58,133` country variables, `7,280` modifiers) → **0 systematic discrepancies**.
- **5 Automated Offline & Formal Gates (100% Green)**:
  - `test_engines_standalone.exe` & `test_offline.exe`: Standalone 4-engine tests (incl. `AtomicEpochBitCache` 4-thread stress), `676/676` Dynamic SigEngine resolution (`Steam 1.37.5.0` & `GOG 1.37.5.2`), `108,028` JIT checks, AVX2 guard-page/CRLF fuzzing, 500K fixed-point fuzzing, 8T `zlib-ng`/`libdeflate` & PKZIP 2.0 hotjoin round-trips, MP sliding-window state machine, 16-thread `mimalloc` stress, and all `17` `version.dll` proxy exports.
  - `tools/audit_hook_boundaries.py`: Automated x64 instruction-boundary audit of all **`156/156`** production inline `HookSpec` entries (`0` misaligned lengths, `0` RIP-relative/branch hazards).
  - `tools/verify_formal_z3.py`: Z3 SMT `QF_BV` (**8/8 PROVED**) formal proofs for fixed-point arithmetic, 256-bit K-SWI zero-false-negative masks, bit-packing injectivity, and `FixedSqrt`.
  - `tools/audit_pe_imports.py` & baseline SSE2 `.pdata` SIMD audit: Verifies **0 Win8+ static imports** across all built DLLs (Windows 7 SP1 x64 safe) and **0 real non-stack aligned SIMD memory operands** across all `2,357` `.pdata` functions.

---

## Disclaimer & License

- Designed for single-player performance; obtain host and lobby agreement before using in multiplayer.
- The EU4 thin-layer source code in this repository is licensed under the [MIT License](LICENSE). It links our four GPL-3.0 core SDK repositories ([`algo_core`](https://github.com/nsYW/algo_core), [`sig_engine`](https://github.com/nsYW/sig_engine), [`engine_core`](https://github.com/nsYW/engine_core), [`clausewitz_kit`](https://github.com/nsYW/clausewitz_kit)) — compiled binaries linked with them are subject to GPL-3.0 — and bundles the following third-party open-source libraries under their respective licenses:
  - [Microsoft mimalloc v2.1.9](src/third_party/mimalloc/LICENSE) (MIT License)
  - [zlib-ng v2.2.4](src/third_party/zlib-ng/LICENSE.md) (zlib License)
  - [libdeflate v1.23](src/third_party/libdeflate/COPYING) (MIT License)
