# J0、W1、W2 与 J1 桌面核验记录

2026-12-18 UTC，分支 `codex/denbar-stream-integration`。本轮起点是 `e242c4090ebd462da21f62197272b3f78adcedd1`。`362545b6` 只用于追溯计划。**本地自动化和模拟联调已完成，三端真机 J1 尚未通过。** 未部署候选、切换共享设备、开闭现场窗口、修改派发或推送。

## 版本和工作项

| 任务 | 本地提交 | 范围 |
| --- | --- | --- |
| J0，T01 | `861f329f`、`d1f94541`、`ff4661b8` | 只读交叉检查媒体进程、身份、实际端口、来源和磁盘策略，提供脱敏资料和独立实验配置 |
| W1，T02～T05 | `551323db`、`55536063` | 持久回执、重放队列、版本、心跳与健康独立验证 |
| W2，T06～T07 | `551323db`、`737ca397` | D1 单局隔离，关窗冻结原客户，保留原 UUID 供持久撤权 |
| J1，T07～T08 | `af6cc9c9` | 真实回环套接字、合成采集、加密媒体和退出证据 |
| 本地复现 | `1bb5df53` | 新测试目录可在版本源文件生成前完成 CMake 配置 |
| Doxygen 与交付 | `177f69f2`、`48b74689` | 严格文档构建、校验原始报告和导出脱敏资料 |

盒子交接为代码 `32c18f7`、交接 `05addf0`。Java 文档 v0.1、`v=1`，18 份 Schema、22 份实例样例及原始资料包的[三份摘要和计算方法](instance-handoff.md#j0-对照基线)已核对。资料包没有 Java 提交号和冻结的实验契约。本轮实验回调用进程内替身，未扩展 v1。正式实例构建收到缺少已协商能力的实验准备时拒绝，不会开窗。

## 候选构建，均未部署

构建源提交 `af6cc9c90f62d75da0e765a4636b9d7e2cfa3d07`。Windows x64，MSYS2 UCRT64，Release，打包时源树干净。后续测试配置、证据导出器、注释和交接文档与构建版本分开记录。媒体包内清单记录 `sourceDirty=false`，依赖锁摘要为 `64039667b92b4a5c5de810bef651768a924ea7aec2905d754f64b8fe204dad9d`。构建物位于本仓忽略的 `cmake-build-workflow/handoff-j1/`，没有提交到 Git。

| 文件 | 版本或说明 | SHA-256 |
| --- | --- | --- |
| `denbar-instance.exe` | 0.1.1，4629514 字节，关闭游戏与测试对端 | `edbd2c9ca2d57bbb1b15283b95349c0758e87e288f679d01f673e719886ebf35` |
| `denbar-instance-0.1.1-af6cc9c9-desktop-win64.zip` | 18 个文件及校验清单，含六个依赖 DLL | `e3ba7572802cd0ef24f8b2e54f30effa5186ada0da6d04af50fdac73476ccba3` |
| 媒体进程 `denbar-stream.exe` | 0.0.0-af6cc9c9，108434452 字节 | `31ab33e2fd373bcf0e5925018f7096cf7ff66f287e8284dc04bad80f0d8b0754` |
| `denbar-stream-af6cc9c9-win64-dev.zip` | 逐项核对 182 个文件，没有实例进程、启动器或运行信任库 | `84a5e31635cefca7e3f1bf0ccccf7021f0f61ddf751b8a77553e6f282caad24c` |
| ZIP 内 `denbar-package.json` | 媒体文件清单 | `adf8c780adaa09cfdd51a55031afed9fa9e3ef76d76058f794465736e8fffc3a` |
| 单文件安装器 `installer/denbar-stream.exe` | 同名分发程序。内嵌 ZIP 字节、摘要和源版本均已核对，未运行 | `06f0e08b4a51de38b53d683edb7c1914169f477ee2c9db510fbe5062f3e9dc5b` |

媒体安装包保留原目录定义与直连功能。实例包独立构建。受管桌面授权只能看到 `"7608024"`。D1 禁止启用游戏或使用旧的直连信任作为实验授权。以上均为开发构建，不能用于证明现场机器正在运行的版本。

## 可交给两端的证据

| 相对路径 | 证据类型 | SHA-256 |
| --- | --- | --- |
| `cmake-build-workflow/handoff-j1/denbar-j1-peer-af6cc9c9.zip` | 8 个文件和独立校验清单，含[两端说明](j1-peer-brief.md) | `b10730e753ac977cbe02fd43e4ed07fa2d77d561ad6d66faccf588b530da9956` |
| [docs/denbar/j1-loopback.json](j1-loopback.json) | 当次回环事件和退出结果 | `36a20214ff5f0be9b1f1068e453692e522e7521f4958d5e5e64a5971aa305985` |
| [docs/denbar/j1/SHA256SUMS](j1/SHA256SUMS) | 8 个静态样例逐文件摘要，含 Windows 专用模板 | `74f161a229413d36794aeed9f319d2e4cfaa664cfdf18be8fb9b49bcc791afb8` |
| [docs/denbar/j1-desktop-profile.example.json](j1-desktop-profile.example.json) | Windows 专用实验档，未应用 | `d2e4d1f6441d2f88971f5a5e0730d5e4bda08784dff75370089837b10f11a76f` |

两端仅需 `denbar-j1-peer-af6cc9c9.zip`。Windows 配置、原始日志、测试 XML、主机真实标识和管理资料不在该 ZIP 内。静态审计表的时间与身份均为合成值。回环实测来自另一组一次性测试身份。两者不可拼接为同一局验收。

## 自动化

| 检查 | 结果 |
| --- | --- |
| 全量 `test_sunshine` | 166 套，1119 项，1103 通过，16 跳过，0 失败。以 `Denbar` 开头的 17 套共 225 项，224 通过，1 跳过。27 个交接场景在同一份通过的 XML 中逐项确认。 |
| 首次配置修复后专项复跑 | `GTEST_FILTER=Denbar*`，17 套，225 项，224 通过，0 失败，跳过直连桌面实时编码与恢复 1 项。此轮 XML 独立通过 27 个场景和 33 项变造检查。交接包保留全量测试的证据。 |
| 跳过范围 | 系统托盘 1、直连桌面实时编码与恢复 1、授权虚拟手柄 1、NVENC 与 AMD VCE 2、无法观察真实鼠标移动 4、Flatpak 6、外部命令 1。开发机 Quick Sync 测试通过，无法代表目标主机。 |
| PowerShell | 身份和档位只读检查 104 项通过。受管镜像、直连、管理凭据、服务、安装、验证、统计、备份和恢复 ACL、单文件安装器的 10 组回归通过。采集报告 24 项，实际 ZIP 展开、同长度损坏及端口冲突 9 项通过。 |
| Web | 13 个文件，224 项通过。 |
| 导出 | `j1_export_checks.py` 验证原始记录，拒绝 29 份异常记录与 4 份异常场景报告。另确认局部报告不能生成交接包、已有文件不被覆盖、相同 XML 生成相同 ZIP。 |
| 构建与文档 | UCRT64 在没有旧版本源文件时可生成测试图并编译对应对象。CMake 检查覆盖实例、Windows 打包和测试配置。`uv run --locked lb-update-clang-format` 后已审阅差异。Dockle 在独立目录用本仓严格配置构建 1298 个 HTML 页面，Doxygen 零警告。 |
| 行覆盖 | 对 `e242c409..af6cc9c9` 原生变更与实际 gcov 行号取交集，全量单测加插桩 WSS 测试端命中 117／117。真实 SCM、实际账号捕获和硬件探测分支没有插桩。该比例仅适用于上述变更行。 |

## 模拟和本机回环

**W1 控制面。** 临时主机证书与临时 CA 在回环建立真实 mTLS WSS，网关为替身。两次进程启动、四次回执，同一命令无协商能力时只持久完成一次拒绝。注入 2600 ms 慢执行时，本轮最长回执 2 ms。22 次心跳，2 次健康报告，健康数据中断超过 15 秒期间仍有心跳。校验了错误服务端名称、重复登记、注册前指令、结果丢失重连、冲突与不支持的恢复。六类已发布命令各投两次。一个任务执行、16 个排队后，超限投递无回执，重新连接后核对持久结果。177 个收发信封和 22 个样例通过 18 份 Schema 校验。该测试没有实际执行 Java 派发。

**W2 媒体面。** 进程内实验替身提供上下文与确认，模拟盒子用临时身份走真实原生握手。原 26 位 ULID 不变，换三个信封、重开一次命令库。先持久化并回执，精确提交五个字段一次，60 秒窗口只报告一次。`201 waiting` → `window_open` 及绝对截止获确认 → 准备成功 → 原生握手 → 原局、角色、唯一启用客户及摘要复核 → `authorized` 一次。目录只有 `"7608024"`，启动和恢复都返回同机 `rtspenc://`。错误入口和明文请求均被拒绝。请求 HEVC 1920×1080、60 fps、20000 kbps，`encoderConfiguration` 为空。

| 同一回环流，2026-12-18 UTC | 数据来源与结果 |
| --- | --- |
| 03:05:56.366 | `CLIENT_CONNECTED`，来源 `enet_control`。一个活动流，输入尚未空闲。仅有 RTSP 预留时不发此事件。 |
| 03:05:56.442 | `FIRST_FRAME`，来源 `complete_video_send`。核过音频密文和视频数据报认证解密。两事件间隔 76 ms，仅为合成负载下的主机观察时间差。 |
| 两次回收投递 | 一次按原会话关窗、一次按原 UUID 撤权、一次关闭原入口。持久信任重载后，用旧证书重连，受保护发现与目录各返回 XML 401。客户、流和应用均归零，输入空闲，D1 不可复用。 |

另以随机顺序连续执行加密回环和回环边界测试 10 轮，20 次用例均通过。每轮用独立状态。测试构建替换采集和输入，发送合成字节，未验证硬件编码、真实手柄、实际测试音、盒子呈现或同机跨局复用。

**失败路径。** [场景与用例](j1/cases.tsv)覆盖错来源、角色或版本冲突、证书不符、到期、旧启动、迟到确认、重投、409、响应丢失、关窗与授权竞争、撤权 503、`status=false`、持久化失败、保档未知。详见[退出和复验顺序](j1-handoff.md#退出与故障对照)。未知即隔离，绝不清空全部信任。

## 真机只读核对

[现场版本和登记依据](j1-handoff.md#版本与现场观察)单列旧版 `0.0.0-89abc612-dirty` 的文件与清单摘要。该机 Windows 10 22H2、RTX 5070，当前桌面可见，公开 HTTP 发现与 HTTPS TLS 握手均成功。未见实例服务，旧媒体缺少实例状态接口。实际地址、公开主机标识和网络观察到的叶摘要仅供受控比对。受保护来源未复核前不得固定新叶。现场没有创建任何实验配对或流。

构建和回环所在的 Windows 11 开发机使用 Intel UHD 730。本机 `--capture-probe` 返回 1，未取得合格的普通账号桌面捕获证据。此结果不反映 RTX 5070 主机的捕获状态。

## 未验证和阻塞归属

- Java 负责人需提供契约提交、实验能力与样例、报告确认和收局顺序，运行 `scripts/dev-interop.sh instance`，核对健康停报时新单被挡和在局保留。由其协调独立实验池、禁派、取消终态和恢复资格。
- Windows 负责人需在独立可重置主机上核对受保护叶、资产绑定、当前盒子来源、空授权与流、可写持久状态、普通合成账号的 DXGI 采集、输入与 NVENC 实测。新镜像默认策略没有精确的 1080p60 组合。确认能力和实测档位并由 Java 登记之前禁止使用 `LAB_1080P60`。
- 盒子负责人需预登记 Moonlight 客户叶摘要，确认 B2 实际构建，留存真实画面、测试音、窗口移动、键盘输入和撤权后旧证书被拒的独立记录。三端须核实同一 UTC 时源和 IPv4 直达。
- 仅在 S2/W2/B2 同版后按[禁派、取消、开局、退出和回退顺序](j1-handoff.md#j1-开始条件与回退)开展 J1。D1 人工复核并保持停派。D2 才验证 `lab.cleanup` 和 `lab.recheck`。W3、W4 的[前期隔离工作](instance-validation.md)不能抵扣 J2 真机十局、J3 游戏、Q17 或 J5。游戏保持关闭。
- 回退以 `e242c4090ebd462da21f62197272b3f78adcedd1` 为本轮源代码边界。现场未变更，无须回滚。未来若已部署，先禁派、排空、冻结、核对撤权和保档，确认无残留后才撤下实例并恢复原受管镜像。归属未知时保留记录、信任及档案并隔离。

## 构建和复验命令

使用干净 Windows 源码副本、锁定子模块和 `docs/denbar/dependencies.lock.json` 记录的 FFmpeg。固定候选的源提交见上表。本次媒体构建和实例构建分别复用了已校验的 FFmpeg 与 JSON 头文件缓存。工作流脚本内部进入 MSYS2 UCRT64。下面从仓库根目录执行，只构建、测试和暂存。实例的 `cmake --install` 仅写入构建目录。

```powershell
uv sync --locked
$msys = 'C:\msys64\msys2_shell.cmd'
.\tools\denbar\develop.ps1 -Action Package -Variant Release
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance -G Ninja -DCMAKE_BUILD_TYPE=Release -DDENBAR_LAB_GAME=OFF -DDENBAR_TEST_PEER=OFF -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar-release/_deps/json-src") && cmake --build cmake-build-instance --parallel 1 && cmake --install cmake-build-instance --component DenbarInstance --prefix cmake-build-instance/candidate'
& $msys -defterm -here -no-start -ucrt64 -c 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests/denbar/develop.Tests.ps1'
.\tools\denbar\develop.ps1 -Action WebTest
```

使用外部缓存时，`FETCHCONTENT_SOURCE_DIR_JSON` 指向缓存中的 `json-src`。制作单文件安装器时使用已验 ZIP 和全新的输出目录。此命令仅适用于上述冻结提交的压缩包名。

```powershell
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -DPACKAGE_ZIP=cmake-build-denbar-release/dist/denbar-stream-af6cc9c9-win64-dev.zip -DOUTPUT_DIR=cmake-build-workflow/j1-installer -P cmake/packaging/managed_installer/package.cmake'
& $msys -defterm -here -no-start -ucrt64 -c 'cd cmake-build-workflow/handoff-j1 && sha256sum -c SHA256SUMS'
```

本次交付总清单 `cmake-build-workflow/handoff-j1/SHA256SUMS` 的 SHA-256 为 `91930a318b81a959607a8af6ada63ef89bee0727633a16609e1b60d45d1f46f5`。验证七项均通过。核对不同构建时，以该次生成的摘要和内嵌版本为准。

在含 `1bb5df53` 和 `48b74689` 的工作副本运行下列回归与导出。输出目标使用新文件名，转换测试日志为 UTF-8 后再读取。测试 XML 和原始日志仅留本机。WSS 临时对端的构建、重放命令及通用 PowerShell 套件见[实例构建与验证](instance-handoff.md#w1-构建与验证)。

```powershell
$work = 'cmake-build-workflow'
New-Item -ItemType Directory -Force -Path $work | Out-Null
$env:GTEST_FILTER = '*'
$env:GTEST_OUTPUT = 'xml:../../cmake-build-workflow/j1-rerun.xml'
.\tools\denbar\develop.ps1 -Action Test -Variant Tests *> "$work/j1-rerun.log"
if (-not $?) { throw 'Native tests failed' }
[IO.File]::WriteAllText((Join-Path $PWD "$work/j1-rerun-utf8.log"), (Get-Content "$work/j1-rerun.log" -Raw), [Text.UTF8Encoding]::new($false))
& $msys -defterm -here -no-start -ucrt64 -c 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests/denbar/j1-evidence.Tests.ps1'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/j1_export_checks.py cmake-build-workflow/j1-rerun.xml --full'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/j1_samples.py cmake-build-workflow/j1-rerun-utf8.log --transport-xml cmake-build-workflow/j1-rerun.xml --transport-out cmake-build-workflow/j1-rerun.json --peer-bundle cmake-build-workflow/j1-rerun.zip'
```

复跑的流编号、事件时间及结果包摘要会变化。`j1-peer-brief.md` 里的版本指向本轮冻结组合，换版本时要重新核对并更新说明，不能仅改包名。
