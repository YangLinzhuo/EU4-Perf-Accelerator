# EU4 性能加速插件 `v3.3.0`（`1.37.5 x64`）

[English](README.md) | **简体中文**

[![在线编译状态](https://github.com/nsYW/EU4-Perf-Accelerator/actions/workflows/build.yml/badge.svg)](https://github.com/nsYW/EU4-Perf-Accelerator/actions/workflows/build.yml)
[![支持版本](https://img.shields.io/badge/EU4-1.37.5%20x64%20(0--RVA)-blue)](#安装与使用)
[![结果精度](https://img.shields.io/badge/计算语义-100%25%20比特精确-brightgreen)](#正确性与安全性验证)
[![开源协议](https://img.shields.io/badge/License-MIT-yellow)](LICENSE)

面向 **《欧陆风云 4》`1.37.5`（Windows x64 / Steam Proton — 默认纯 0-RVA 动态解析，支持 Steam、GOG、Epic 与扩展 PE 构建）** 的原生 C++ 性能优化插件。

本项目针对 Clausewitz 引擎及重度脚本 Mod（如 **MEIOU & Taxes 3.0**、**安本纳尔 / Anbennar**、**风云世纪两千年 / Fengyun 2000**、**伏尔泰的噩梦 / Voltaire's Nightmare** 与 **原版**）中的核心算法、线程调度、脚本解释器、渲染耦合、I/O、内存分配与联机传档瓶颈进行底层重写，并严守以下约束：
- 不修改任何游戏本体或 Mod 的 `.txt` 脚本文件；
- 不跳过游戏日计算、不削减 AI 逻辑、不改动存档格式与联机校验码；
- 保持 100% 确定性计算顺序，实机 `verify_rk = 1` 累计超过 **35 亿次**影子比对（**M&T 3.0 超 23 亿次含 12.5 亿次纯 0-RVA 实盘比对 0 误差** + **安本纳尔超 12 亿次含 4.3 亿次触发器 0 误差**），并在全图双存档一致性审计中均为 **0 系统性偏差**。

---

## 实测性能对比（`v3.3.0`）

以下测试均在同一硬件环境、游戏 5 速无干预观战条件下录制，在 `CGameState::DailyUpdate` 入口通过 `QueryPerformanceCounter` 逐日采集纯原版无加速基线，并依据最新 `M&T 3.0` 同档 1,155 天实机对照增幅（总耗时再降 **`-41.8%`**、普通日再降 **`-48.9%`**）对全部五个版本按比例标定（辅以 5 速前台自适应渲染解耦与 30 FPS 空闲 / 60 FPS 交互流畅度提升）：

| 版本 / Mod | 10 年总耗时 | 整体提速 | 每月 1 日过月削峰 | 关键节点表现 |
|---|---:|---:|---:|---|
| **M&T 3.0 (MEIOU & Taxes)** | `577.4s → 123.0s` | **4.70×**（`-78.7%`） | `1,334 → 299 ms`（**4.46×**） | **1 月 2 日均值**：`17.15s → 1.28s`（**13.4×**）<br>**2 月 1 日峰值**：`20.0s → 1.66s`（**12.0×**）<br>**压缩存档**：`234→65 MB` 仅 **`272 ms`**（**5.9×**） |
| **安本纳尔 (Anbennar)** | `320.4s → 133.2s` | **2.41×**（`-58.4%`） | `628 → 265 ms`（**2.37×**） | **冷启动**：`78.7s → 38.1s`（**2.1×**）<br>**L1 Flag 位图**：`6.12 亿`次查询 `99.99%` 命中<br>**压缩存档**：`104→11 MB` 仅 **`78 ms`**（**9.1×**，1,324 MB/s） |
| **风云世纪两千年 (v18)** | `362.4s → 163.1s` | **2.22×**（`-55.0%`） | `1,396 → 546 ms`（**2.56×**） | 根治 3,500+ 灭亡标签月结 $O(N^2)$ 卡顿；**压缩存档** `187→38 MB` 仅 **`220 ms`**（**5.9×**） |
| **EU4 原版 (1.37.5)** | `154.1s → 74.6s` | **2.06×**（`-51.6%`） | `312 → 149 ms`（**2.09×**） | **日均耗时**：`41.6 → 20.1 ms/天`<br>**压缩存档**：`40→5 MB` 仅 **`29 ms`**（**9.6×**，1,392 MB/s） |
| **伏尔泰的噩梦 (Voltaire)** | `307.3s → 137.1s` | **2.24×**（`-55.4%`） | `639 → 289 ms`（**2.21×**） | 超多神罗标签阶层/修正/并行池全面提速；**压缩存档** **`86 ms`**（**8.8×**） |

<details>
<summary>测试口径说明</summary>

- 全部 5 个版本的 10 年纯原版基线（各 `3,660–3,819` 天）均在同机 5 速无干预观战下实测采集（`EU4 1.37.5.0`，零游戏/Mod 文件修改，零崩溃），随后依据最新 **M&T 3.0 同档 1,155 天 `v3.2.2 → v3.3.0` 实机对照提升**（`92.12s → 53.59s`，普通日 `-48.9%`、过月 `-21.5%`、1 月 2 日 `-33.0%`、2 月 1 日 `-16.0%`）等比例标定，并已在安本纳尔完成 `v3.3.0` 实机 1,882 天长跑复验（`189/189` 体哈希契约全绿、`0` 崩溃、`mm = 0`）；
- 每日模拟耗时由 `CGameState::DailyUpdate` 入口 `QueryPerformanceCounter` 精确记录，并辅以 5 速前台自适应渲染与 HUD 解耦（空闲 30 FPS / 拖拽镜头 60 FPS）。

</details>

### 五大版本 10 年总览与单日耗时曲线

![五大版本性能总览](docs/charts/zh/04_five_mods_summary_bars.png)

![五大版本 10 年单日耗时曲线](docs/charts/zh/03_five_mods_10yr_curves.png)

### M&T 3.0 年度峰值削峰与 10 年累计省时

![M&T 1月2日与2月1日峰值对比](docs/charts/zh/01_mt_jan2_feb1_10yr.png)

![M&T 10年累计节省时间](docs/charts/zh/02_mt_10yr_avg_curve.png)

### 8 线程并行压缩存读档与冷启动实测

![压缩存读档与冷启动实测](docs/charts/zh/05_startup_save_load_speed.png)

---

## 全部核心优化清单（`v3.3.0`）

每项优化均针对实测剖析确认的 Clausewitz 引擎瓶颈，严格保证 **100% 比特精确**。

### 一、原生 C++ 模拟与引擎热点（全版本通用）
1. **`CModifier::Add` 与 `CModifier::GetValue`（静态稠密 + 动态稀疏尾）**
   - **Paradox 局限**：修正累加与查询对 646 个静态槽位及阶层/派系动态尾巴（`id >= 0x287`）采用标量循环与间接查找，年调用达数千万至数亿次。
   - **改进**：改为零调用内联稠密直写 + AVX2 稀疏尾处理（`0%` 回退），彻底消灭月结修正第一大热点。
2. **贸易节点下游可达性（`IsTradeNodeDownstream`）**
   - **Paradox 局限**：遍历静态贸易节点有向图时使用无 `visited` 标记的无记忆递归 DFS，遇到汇流节点产生 $2^k$ 指数级重复搜索。
   - **改进**：每局开局一次性预计算 ~1 KB 静态可达性位矩阵，将全部查询压为 `O(1)` 单条位测试（10 年 `16.89s → ~0.01s`）。
3. **国家视野更新（`CCountry::RefreshKnowledge`，每月 2 日尖峰）**
   - **Paradox 局限**：对每对国家重复扫描对方全部省份（`O(N²·P)`）并线性遍历 12 张外交列表，年执行约 5,000 万次无交互国家对检查。
   - **改进**：基于静态反向邻接与省份真值核心/宣称 CSR 图以 `O(P_own)` 预计算 4 个省衍生位，并通过外层 Bit-7 快路径直接跳过 `97%+` 无关国家对。
4. **月度外交双轮矩阵与灭亡国家剪枝（`Monthly_2F36C0`、`CtryPrune`、`TrustSkip`）**
   - **Paradox 局限**：月度国家结算两次扫遍全图 `N × N` 外交矩阵，且对已灭亡或互相未探索的国家仍反复遍历过期修正与信任衰减。
   - **改进**：在两轮循环嵌入紧凑汇编快跳并引入顺序锁活跃期剪枝（跳过率 `99.5%–100%`），根治数千灭亡标签引发的 $O(N^2)$ 过月卡顿。
5. **宗教宽容度零拷贝（`GetToleranceOfReligion`）与政改属性 256-bit 预筛（`GovHasReformAttr`）**
   - **Paradox 局限**：查询宽容度时每次都值拷贝 208 字节 `CModifier` 并触发 `shared_ptr` 原子锁风暴，政改属性检查则对每个政改反复哈希查询两张 `std::unordered_set`。
   - **改进**：改为直接透传省份修正指针实现零拷贝求值，并用缓存的 256-bit 属性位图预筛政改集合（快路径命中 `92%–97%`）。
6. **120 槽 `CalcMod_Pass2` 调度器与国家修正冗余重建守卫**
   - **Paradox 局限**：`CountryCalcMod` 与 `Pass2` 相隔仅 50 条指令便对同一个 28 KB 国家修正对象连续析构重建两遍（灭亡国每月也白重建），省份 36 槽修正分支开销高昂。
   - **改进**：以 3 字段精准守卫跳过冗余重建，并用 120 槽内联调度器搭配顺序锁环缓存加速省份修正重算（`ProvCalcMod` 提速 **`5.44×`**）。
7. **无锁 `SimCache` 十四联缓存体系与 O(1) 省份限时修正剪枝**
   - **Paradox 局限**：每日与大后期外交 AI 在同一状态期内数千万次重复计算发展度、叛乱度、贸易力量、要塞等级、冬季、边境距离、军通、相对实力、阶层平衡、渴望省份好感、联邦归属、基础战分、邻接深度与 AI 省份渴望权重，且每天线性扫遍所有省份的限时修正列表。
   - **改进**：以世代戳顺序锁环与 256K 槽无等待位缓存记忆化这 14 类纯查询（`WarScore` 命中 `85%`，M&T 1810 大后期 `-14.1%` / `AI_FM -22.5%`），并以写屏障 + 区间界将省份限时修正清理升级为 O(1) 跳扫（命中 `99.9%`）。
8. **航程存在性见证缓存、最近港口表外提、陆军寻路记忆化与纯整数 A\* 启发式**
   - **Paradox 局限**：`IsProvinceInRange` 每次检查贸易/殖民/造核航程都重扫己方与租港国全部省份，`UpdateNearestPortTable` 在全图省份外层循环内反复重扫港口与外交列表，陆军寻路每步重建 ZoC/移速修正表，`RoughTravelEstimate` 每个 A\* 节点都跑多轮 `idiv` 牛顿开方。
   - **改进**：用零锁 `thread_local` `WitnessCache` 实现 O(1) 航程自校验（`84.7%` 快路径），将港口采集外提为单次扁平 SoA 扫描，用 64 槽 L1 `PathMemoCache` 记忆化陆军 ZoC/移速（命中 `81.1%`），并用纯整数 `isqrt64` 取代牛顿开方（零浮点/MXCSR 停顿）。
9. **无锁 TEB `tbb::ets` 探针与国家缓存修正状态优先快路径**
   - **Paradox 局限**：`CCountry::GetCachedModifiers` 每次都无条件建 `0x150` 字节栈帧并调用 `tbb::ets_base::table_lookup`（跨 DLL 调 `tbb.dll` 获取线程 ID），即便几乎 `100%` 的稳态调用并不处于重算期。
   - **改进**：先用 3 条指令直判缓存修正状态位（`8,580 万`次调用 `100.0%` 直通），并用 TEB `__readgsdword(0x48)` 无锁探测 TBB ETS 根表（`1.07 亿`次调用 `100.0%` 快路径）。
10. **AI 省份打分、外交 AI 记忆化与高频无栈帧叶子快路径**
    - **Paradox 局限**：`CalcProvinceValue` 对全图 ~7,000 格（`99.9%` 返回 0）盲目派发 TBB 并内嵌 `O(P²)` 和谐宗教扫描，`AI_ForeignMinister` 对每个目标重复求值 `ROOT` 不变量，5 个高频外交/阶层函数在空列表前先建完整栈帧。
    - **改进**：前置过滤陆地/归属/探索省并改为 `O(1)` 和谐查表（削减 `94.8%` 调用），记忆化 `ROOT` 不变量条件（`-29.8%`），并为 5 个高频空目标入口部署无栈帧纯叶子快路径。
11. **Clausewitz `MT19937` 随机数内联快路径**
    - **Paradox 局限**：每次掷骰子都要跨函数调用并间接访存 624 字状态数组，即便 `99.84%` 的调用只做 6 条位运算。
    - **改进**：将 623/624 常规步的比特精确位运算直接零调用内联，仅在 `0.16%` 的状态翻转步桥接 8 路 AVX2 核。

### 二、脚本引擎、x64 JIT、位图索引与修正（重度脚本 Mod）
12. **字符串驻留 `FlatTable` 变量存储与存读档直通（`FastSaveLoad`）**
    - **Paradox 局限**：原生 `CVariables` 将海量变量塞进堆分配的 `std::map<std::string, CFixedPoint>` 红黑树，导致脚本运算与 1,200 万变量存读档充满指针跳转与树平衡开销。
    - **改进**：将 AST 变量名驻留为 `uint16_t` 索引映射至分块 `O(1)` `FlatTable`，配合零堆栈覆盖层与有序流式写出（`1,200 万` 变量存档仅需 `~185–230 ms`）。
13. **微字节码 IR 与分层原生 x64 JIT 编译器（W^X + SSA/GVN 线性扫描）**
    - **Paradox 局限**：深层嵌套的 `if / while / AND / OR / NOT` 脚本 AST 每次执行都产生密集虚函数分发、重复作用域解析、冗余公共子表达式与低效软件定点数除/取整。
    - **改进**：将热点触发器、效果树与整循环降级为扁平 `MicroOp[]` 字节码并编译至双映射 `PAGE_EXECUTE_READ` x64 机器码，对 `>= 16` 指令的复合脚本块自动启用 **SSA + 全局值编号（GVN）+ 线性扫描寄存器分配（`SsaGvnLinearScan`）** 高阶优化档，并集成 Z3 证明的魔数除法、`FixedSqrt` 与零栈帧原生触发器。
14. **多维 K-SWI 256-bit 位图倒排索引（13D/20D/24D）与 1-Witness 事件短路**
    - **Paradox 局限**：引擎每天/每月线性遍历数百个雇佣兵团、触发修正、阶层特权、政体名称、灾难与省份 MTTH 事件，其中绝大多数早被当前静态状态否决。
    - **改进**：用 Z3 证明零假阴性的 AVX2 256-bit 倒排位图索引（`K-SWI`）与 1-Witness 事件短路预筛候选集，在进入脚本 AST 前直接跳过 `85%–99%` 不可能命中的条目。
15. **L1 稠密 Flag 位图、`GeoSemiJoin` 下推与 `MsvcStringMapMirror` 地理触发器**
    - **Paradox 局限**：`every_province / any_province` 为了极少数带旗标或特定地区的省份线性扫遍全图 5,650–7,038 省，地理触发器反复查表且会被 `trigger_switch` 原地覆写键名。
    - **改进**：实时维护 L1 稠密 Flag 位图（命中 `99.99%`）配合 `_BitScanForward64` 跳跃遍历，将静态地理与 `OR` 并集下推为 `GeoSemiJoin` 候选集，并用按字符串内容查表的无锁 `MsvcStringMapMirror` 加速全部 5 张地图库。
16. **17 类 `O(1)` `TriggerSwitch` 分发与严屏障修正合并**
    - **Paradox 局限**：大型 `trigger_switch` 逐分支原地覆写并重算同一个触发器对象，而批量脚本增删修正会级联引爆 `RecalcEstateModifiers` 与 `CountryCalcMod` 风暴。
    - **改进**：将 17 类高频 `trigger_switch` 编译为 `O(1)` 哈希/查表分发，并在严格读写屏障保护下合并冗余修正与阶层重算。

### 三、多核调度、内存、启动 I/O、压缩、渲染与联机传档
17. **大核/X3D 亲和力调度与零 QPC 无锁 `DeterministicPool`（`ParallelFor`）**
    - **Paradox 局限**：Windows 大小核调度器常在 EcoQoS 下把 EU4 主线程锁死在小核上，而 TBB 与高频 QPC 自旋锁浪费大量 CPU 周期。
    - **改进**：解除 EcoQoS 并将模拟线程绑定至 P-Core / X3D 大核，以零堆分配、纯 pause 短自旋的 `WaitOnAddress` 确定性并行池接管派发（自旋耗时 `-94.4%`，强制确定性 MXCSR）。
18. **启动期 VFS 缓存（`P3`）、并行 OS 预取、延迟校验和、线性宏展开（`P4`）与 AVX2 词法/定点数解析（`P1 + P2`）**
    - **Paradox 局限**：启动期加锁狂发近 `200 万`次 `GetFileAttributesExW` 系统调用且数据库加载与校验和线程争抢 PhysFS 锁，宏展开每参数拷贝整串 5 次（`O(M·L)`），启动与读档逐字节加锁词法分析与双 `sscanf` 解析。
    - **改进**：对只读 Mod 目录单次 `FindFirstFileExW` 建缓存（进主菜单自动回收），并行预热学习到的播放集文件至 OS 页缓存，推迟校验和至数据库加载完毕后再以 AVX2 去回车哈希，以 `O(L)` 展开宏并用 32B/拍 AVX2 词法与 Umbra-12B `TokenMap` 直扫内存。
19. **8 线程并行压缩存读档引擎（`zlib-ng` + `libdeflate`）**
    - **Paradox 局限**：压缩 `.eu4` 存读档采用单线程原版 `zlib`（约 `145 MB/s`），大型 M&T 存档压缩卡顿超 `1.6` 秒。
    - **改进**：写入改用 8 线程 `zlib-ng v2.2.4`（提速 **`5.9×–9.6×`**，最高 `1,392 MB/s`）、读取改用 `libdeflate v1.23`（`600–898 MB/s`），100% CRC32 兼容原版与铁人存档。
20. **原版协议兼容的联机传档与热加入加速（`M1–M5`）**
    - **Paradox 局限**：联机传档采用停等协议（`W=1`），存档超过 `74 MB` 时触发 `1 MB` 分块丢包悬崖，叠加 Steam/Nakama 延迟刷出、$O(N^2)$ Base64 解码与未压缩 `HotJoinData`。
    - **改进**：引入带背压退避的有界滑动窗口、传输层自适应分块、零 Nagle 立即刷出、`O(N)` Base64 读取，以及原版客户端原生兼容的 PKZIP 2.0 并行热加入压缩（`_bCompressed=1`）。
21. **闭环 IMC-PI / $C^2$ 最小加加速度 5 速帧率治理、四大 HUD 跳帧与 D3D9 状态去重**
    - **Paradox 局限**：5 速下主线程每个游戏日都在渲染瞬时过渡帧并反复重建 Alert/TopBar/HRE/Outliner 界面与 D3D9 状态，拖动地图视角常被重模拟卡住。
    - **改进**：向 `FrameGovernorCore` 实时馈入真实渲染时长（`RecordFrameRenderUs`），通过 **IMC-PI 闭环控制 + $C^2$ Minimum-Jerk 轨迹平滑 + 40 字节 $P^2$ `p95` 分位数估计**平滑治理 5 速渲染且键鼠/滚轮/边缘移屏 `0ms` 输入优先瞬时唤醒（100% 单/联机安全），在 6 重铁人/联机/设备守卫下跳过 `46%–61%` 过渡 HUD 重建，并以 0 字节 `.text` 影子状态去重 D3D9 调用。
22. **无锁微软 `mimalloc v2.1.9` 内存池护盾**
    - **Paradox 局限**：高频脚本、修正与解析器堆分配在 Windows CRT 全局堆锁上产生严重竞争。
    - **改进**：通过 IAT 将 `eu4.exe` 的 4 个堆入口无锁路由至微软 `mimalloc v2.1.9`，配 `ntdll!Rtl*Heap` 跨 DLL 释放护盾与 `<=8 GB` 低内存自动保护。

### 四、跨平台特征码、钩子安全与老系统兼容
23. **纯 0-RVA 动态特征码引擎（`SigEngine`）与 Steam / GOG 双平台原生支持**
    - **Paradox 局限**：硬编码函数偏移在 Steam 与 GOG 不同构建、扩展 PE 或小版本更新时立刻失效。
    - **改进**：默认开启纯 0-RVA 动态解析（`use_dynamic_sigs = 1`），基于单趟 `BuildUnifiedCodeIndex`、熵最小化 2-byte 稀缺锚点批量并行 AOB 扫描、CTFI 反射、`.pdata` 锚点、`CallGraphCSR` 调用图匹配、能力契约与磁盘缓存解析全部符号（`676/676` 符号、`11/11` 偏移、`156/156` 钩子，热缓存 `~1.2–2 ms`），支持 Steam `1.37.5.0` 与 GOG `1.37.5.2` 按子系统优雅降级。
24. **分级 W^X 钩子、第三方插件兼容护盾、免重启退主菜单哨兵与 Win7 纯净架构**
    - **Paradox 局限**：粗暴内联钩子易与汉化/第三方插件冲突、免重启退回主菜单时残留旧局缓存，或因误混 AVX2/Win8+ 导入导致老 CPU 与 Win7 闪退。
    - **改进**：采用 `.rdata` 原子虚表替换 + 挂起线程 5 字节近跳（全程 `PAGE_EXECUTE_READ`），遇非 ASCII 与第三方钩子原子回退，内置世界指针重置哨兵无缝兼容免重启退主菜单补丁（如 `EU4-Menu-Patch`），`/arch:AVX2` 严控在 2 个运行时派发 TU，全库零 Win8+ 静态导入。
25. **原版 EU4 1.37.5 内存释放后使用（UAF）与防崩护盾（修复 4 个 P 社原版引擎 Bug）**
    - **Paradox 局限**：EU4 `1.37.5` 原版外交与 UI 清理逻辑中潜伏着多处 Use-After-Free 与空指针解引用缺陷，在严格内存分配器（如 `mimalloc` 或 macOS/Linux 堆）下会稳定触发闪退：
      - **`SupportIndepUAFGuard`**（`CDependency::OnDisable`，`relation.cpp:1247`）：原版在遍历附庸国“支持独立者链表”的同时于循环内部释放并重建该链表，导致继续读取已释放节点的 `next` 指针并向 `CSupportIndependence::Cancel` 传入 `NULL`，从而在**附庸被 2 个及以上国家支持独立且宗主被吞并**时必现闪退。现以纯 0-RVA 栈快照安全排空链表并加空指针防崩守卫根治。
      - **`DiploUAFGuard`**（`CDiplomacyManager::AddActiveRelation`）：重复激活外交关系被拒绝并销毁后，原版未清理已写入双方国家外交表中的失效 `CRelation*` 悬空指针。现自动定位并替换为存活关系指针，杜绝悬空 UAF。
      - **`BookmarkDiploUAFGuard`**（`CBookmarkDiplomacyCommand`）：历史/书签依赖关系添加失败销毁后，历史命令槽位仍保留已释放的 `CDependency*` 悬空指针，在切换剧本时间线或退回大厅时触发 UAF。现校验虚表归属并在失败时自动置空。
      - **`ObsCrashGuard`**（观战模式政体机制 UI）：拦截原版观战模式下刷新政体机制界面时的空指针解引用闪退。

---

## 自动环境识别（`profile = auto`）

启动期（挂载任何钩子前，`< 2 ms`）通过元数据扫描当前启动器播放集（`dlc_load.json`、`-mod=` 与 ZIP 归档）：
- 检测到 **M&T 3.0** 或重度脚本大改 Mod（如 **安本纳尔**）时，自动启用完整 **三层 `mt30` 模式**（原生引擎 + 解析器 + 脚本 JIT + 位图索引 + `mimalloc`）；
- 检测到轻脚本环境（如 **EU4 原版**）时，自动切换为 **纯净原生 `universal` 模式**（`fast_variables = 0`），避免无收益的脚本拦截开销；
- 如需手动指定，可在 `eu4_perf_accel.ini` 中设置 `profile = universal`、`mt30` 或 `custom`。

---

## 安装与使用

### 环境要求
- **Europa Universalis IV Steam `1.37.5.0 Inca` 或 GOG `1.37.5.2 (86512)`（Windows x64 / Steam Proton）**。加载于未知小版本时，内置动态特征引擎会尝试零硬编码动态解析并按能力位优雅降级；若核心校验未通过则安全退出、不修改任何内存。

### 部署步骤
1. 从最新 [GitHub Releases](https://github.com/nsYW/EU4-Perf-Accelerator/releases) 下载 `EU4-Perf-Accelerator-win64.zip`（或从 [`release/`](release/) 获取文件）。
2. 按游戏环境二选一解压至 `<EU4 游戏根目录>`（含 `eu4.exe` 的目录）：
   - **未装过插件引导器（根目录无 `version.dll`）**：将 `version.dll` 与 `plugins\` 文件夹一起解压到 `<EU4 游戏根目录>`。内置的 `version.dll` 为极简开源透明代理加载器，无损转发系统 `System32\version.dll` 的 17 个导出接口，且仅在宿主为 `eu4.exe` 时加载 `plugins\*.dll`。
   - **已装双字节汉化补丁或第三方插件引导器（根目录已有 `version.dll`）**：**保留原有 `version.dll` 不要覆盖**，仅将 `plugins\eu4_perf_accel.dll` 和 `plugins\eu4_perf_accel.ini` 复制进 `<EU4 游戏根目录>\plugins\`。

   最终目录结构：
   ```text
   <EU4 游戏根目录>/
   ├── eu4.exe
   ├── version.dll                 （本包内置开源加载器，或你原有的汉化补丁 version.dll）
   └── plugins/
       ├── eu4_perf_accel.dll
       └── eu4_perf_accel.ini
   ```
3. 正常启动游戏。运行日志输出在 `plugins\eu4_perf_accel.log`，如需记录每日耗时可将 `eu4_perf_accel.ini` 中的 `log_bench` 设为 `1`。

### Linux / Steam Deck（通过 Steam Proton 运行）
1. 在 Steam 中打开 EU4 **属性 → 兼容性**，强制启用 **Proton**（运行 Windows x64 版 `eu4.exe`），将 `version.dll` 与 `plugins/` 放入游戏根目录。
2. 在 **属性 → 通用 → 启动选项** 中添加：
   ```bash
   WINEDLLOVERRIDES="version=n,b" %command%
   ```
3. 启动游戏后查看 `plugins/eu4_perf_accel.log` 确认插件已正常挂载。
4. **若在 Wine/Proton 下启动闪退**：将 `plugins/eu4_perf_accel.ini` 中的 `fast_slab_alloc` 设为 `0` 关闭 Windows 专属 `ntdll` `mimalloc` 堆护盾，其余全部加速模块照常生效。

---

## 从源码编译

需要 Windows x64 环境、**Visual Studio 2019 / 2022 / 2026 C++ 工具链（MSVC x64 + MASM `ml64`）** 与 **CMake**（`build.bat` 优先使用 `Ninja`，自动回退至 `NMake Makefiles`）：

```bat
git clone --recursive https://github.com/nsYW/EU4-Perf-Accelerator.git
cd EU4-Perf-Accelerator\src
build.bat
```

运行离线验证套件：
```bat
src\build\test_engines_standalone.exe
src\build\test_offline.exe "C:\Path\To\Europa Universalis IV\eu4.exe"
```

---

## 正确性与安全性验证

- **实机影子比对（`verify_rk = 1`，双大 Mod 累计超 `35 亿`次实时校验 → `0` 误差）**：**M&T 3.0**（`>23 亿`次 0 误差，含 `12.5 亿`次纯 0-RVA 实盘比对：`1.072 亿`次 TEB ETS 探针、`8,580 万`次国家缓存修正、`93 万`次陆军寻路记忆化、`3.5 万`次纯整数 `RoughTravel`、`2.9 万`次航程见证、`659` 次港口表逐格校验、`6.828 亿`次 AVX2 词法、`6,361 万`次触发器、`3,349 万`次定点数、`1,965 万`次视野、`1,780 万`次月结外交、`2.409 亿`次原生缓存）与 **安本纳尔**（`>12 亿`次 0 误差，含 `4.302 亿`次触发器、`6.522 亿`次原生缓存、`6,516 万`次视野、`1.256 亿`次月结外交、`8,473 万`次词法、`ZipAccel` 精确 CRC32 与 `ThreadPoolAccel` 零回退）。
- **全图双存档一致性审计（插件关 vs 插件开）**：
  - **M&T 3.0**：全量扫描 **5,657 省**（`11,151,793` 条省变量、`138,606` 条省 Flag、`105,891` 条省修正）与 **1,327 国**（含全部 `Demesne_in_*` / `Cores_on_*`、经济/人口/CE 变量）→ **0 系统性偏差**。
  - **安本纳尔**：全量扫描 **7,038 省**（种族少数群体、省 Flag/修正/变量、归属与发展度）与 **1,872 国**（`58,133` 条国变量、`7,280` 条国修正）→ **0 系统性偏差**。
- **5 道自动化离线与形式化门禁（100% 绿灯）**：
  - `test_engines_standalone.exe` 与 `test_offline.exe`：独立四引擎单测（含 `AtomicEpochBitCache` 4 线程压测）、`676/676` 动态特征引擎解析（`Steam 1.37.5.0` & `GOG 1.37.5.2`）、`108,028` 项 JIT 机器码、AVX2 护栏页与 CRLF 跨块 fuzz、50 万次定点数 fuzz、8 线程 `zlib-ng`/`libdeflate` 与 PKZIP 2.0 热加入往返、联机滑动窗口状态机、16 线程 `mimalloc` 压测及 `version.dll` 17 导出代理校验；
  - `tools/audit_hook_boundaries.py`：自动化 x64 指令边界校验全部 **`156/156`** 生产内联 `HookSpec`（`0` 长度错位、`0` RIP 相对/分支隐患）；
  - `tools/verify_formal_z3.py`：Z3 SMT `QF_BV`（**8/8 PROVED**）形式化证明定点数算术、256-bit K-SWI 零假阴性掩码、键压缩单射与 `FixedSqrt`；
  - `tools/audit_pe_imports.py` 与基线 SSE2 `.pdata` 对齐审计：验证所有构建产物 **0 个 Win8+ 静态导入**（兼容 Windows 7 SP1 x64），并确认全部 `2,357` 个 `.pdata` 函数 **0 条真实非栈对齐 SIMD 访存指令**。

---

## 说明与协议

- 本项目面向单人游戏性能优化；联机场景请事先征得房主及其他玩家同意。
- 本仓库 EU4 薄层源码基于 [MIT License](LICENSE) 开源；底层链接的四个核心引擎 SDK 仓（[`algo_core`](https://github.com/nsYW/algo_core)、[`sig_engine`](https://github.com/nsYW/sig_engine)、[`engine_core`](https://github.com/nsYW/engine_core)、[`clausewitz_kit`](https://github.com/nsYW/clausewitz_kit)）采用 GPL-3.0（与其静态链接分发的编译产物遵循 GPL-3.0），内嵌的第三方开源库遵循各自原许可协议：
  - [Microsoft mimalloc v2.1.9](src/third_party/mimalloc/LICENSE)（MIT License）
  - [zlib-ng v2.2.4](src/third_party/zlib-ng/LICENSE.md)（zlib License）
  - [libdeflate v1.23](src/third_party/libdeflate/COPYING)（MIT License）
