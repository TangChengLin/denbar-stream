# J0、W1 至 W4 本仓验证记录

这是上轮构建的历史记录。当前桌面接入限制、脱敏样例与现场证据见 [J1 交接](j1-handoff.md)。

适用范围为 Windows x64 隔离构建。开局入口固定为 RK3576 盒子 PC 界面 →「云桌面」→ 点击「开始」。没有从盒子或网页直达 Windows 的开局通道。构建与上机命令、部署前提、端口、两类媒体 ID 和回退顺序见[实例交接](instance-handoff.md)。

## 版本和边界

从 `362545b6` 开始，Java 资料为 2026-12-17 转交的三端 ZIP，文档 v0.1，信封 `v=1`。[三份完整摘要和计算方法](instance-handoff.md#j0-对照基线)用于锁定本次输入。未收到 Java 提交号、新的实验样例、主机运行身份或批准的游戏白名单。`lab.*` 仅用进程内替身验证，没有向 v1 添加实验报文或从普通命令推断实验能力。

计划编号为 J0（T01）、W1（T02～T05）、W2（T06～T07）、W3（T09～T10）、W4（T13～T16）。交接范围限本仓，尚未达到三端同版验收条件。

| 本仓任务 | 本地提交 | 交付内容 |
| --- | --- | --- |
| J0、W1 | `b83a48fd` | 独立服务、v1 收发、持久命令和本机证书固定 |
| W1、W2 | `28c177b0` | 真实媒体和输入观测、定向撤权及直连回归 |
| W2、W3 | `a95e381b` | 本局开窗、授权、错误处理、清理和复检 |
| W1、W2 | `f731ff0b` | 主机身份、信任库可替换性、输入初始化和无副作用的入口状态 |
| W1、W3 | `4ddbb22b` | 命令持久性、残留检查和断线重连回归 |
| W3、W4 | `353f0ae1` | 离线撤权、关窗丢响应核账、单款游戏启动器及真实 HTTPS 开窗去重回归 |
| J0、W1、W2 | `23954000` | 六类发布样例双投、未连接的流身份隔离和控制连接早于视频的回归 |

## 本机自动化

2026-12-17 至 12-18 在 Windows x64、MSYS2 UCRT64 与 `cmake-build-denbar/tests/test_sunshine.exe` 上验证。完整命令见[构建与验证](instance-handoff.md#w1-构建与验证)。测试使用临时信任库、合成证书和一次性命令库。

- `.\tools\denbar\develop.ps1 -Action Test -Variant Tests` 共 166 个测试套件、1,106 项，1,094 通过、12 跳过、0 失败。跳过项为系统托盘 1、原直连实时编码与恢复 1、授权虚拟手柄 1、NVENC 和 AMD VCE 编码 2、Flatpak 安装器相关 6、外部简单命令 1。单独重跑 70 项实例测试与 11 项 HTTPS、RTSP、配对和媒体统计回归，81 项全部通过。日志为 `cmake-build-workflow/instance-final-tests.log` 和 `cmake-build-workflow/instance-final-focus.log`，后者第一行列出完整过滤条件。
- `gcovr` 统计链接到测试程序的实例命令、协议、管理客户端、开窗、游戏租约与回收逻辑及关联头文件，命中 785／789 行。开窗、游戏租约、管理客户端和回收源文件均达到 100% 行覆盖。仍有未覆盖的 SQLite 绑定、HMAC、随机数错误等路径。此统计不含 SCM、WSS 传输、控制台和 GPU 探测、实际游戏进程代理。完整改动未达到 100% 覆盖。详见 `cmake-build-workflow/instance-coverage.txt`。
- 媒体侧另将 `gcovr` 的可执行行与 `362545b6..353f0ae1` 的新增行取交集，命中 121／139 行。未覆盖项包括非回环管理访问拒绝、活动 RTSP 连接的证书和代次、真实应用启动及 ENet 连接与断开。详见 `cmake-build-workflow/media-changed-coverage.txt`。
- `uv sync --locked` 和 `uv run --locked lb-update-clang-format` 成功，复核差异后没有夹带格式化其他文件。Doxygen 对实例、启动器、媒体观察头文件和实例单测开启警告即失败检查，零警告。扩大到既有 HTTPS、配对、RTSP 和媒体统计测试文件后，基线 35 条文档警告，现存 34 条，新增 0 条。两处 CMake 文件及基线对照的 LF 副本通过 `cmake-lint`。
- PowerShell 回归通过 `service-image`、`direct-desktop`、`service-credentials`（21）、`service`（151）、`installer-image`、`verify-install`（19）、`session-statistics`（15）、`backup-acl`（3）、`recovery-acl`、`single-file`。另用只调整仓库相对路径和报告输出位置的脚本副本运行 `collect-session-report`，24 项通过，原有报告的摘要未变。
- 独立 Release 分别构建桌面、游戏和回环测试端，游戏与测试端选项不能同时启用。两个候选包分别含 18 和 19 个载荷文件及各自的 `SHA256SUMS`。检查了 DLL 依赖、启动器 GUI 子系统、无效参数和无服务许可时拒绝启动。未安装 SCM 服务或运行真实游戏。
- `tests/denbar/develop.Tests.ps1 -PackagePath <媒体 ZIP>` 完成 9 项暂存完整性和 TCP、UDP 端口冲突检查。媒体清单 170 个文件的路径、大小和 SHA-256 全部匹配，清单的依赖锁摘要与仓库相同。包内媒体程序与 CPack 暂存件一致。对未裁剪构建物另做了一次 UCRT64 `strip`，两份 PE 仅时间戳和校验和不同，两个校验和均通过 Windows 复算。安装器内的 ZIP 与上述通过检查的 61,655,620 字节原文件逐字节一致。未运行安装器。
- 另从暂存目录调用 `service-core.ps1` 的 `Get-DenbarPackage`，按原服务部署规则识别包号 `353f0ae1-d1d99879393b`。仅检查受管配置生成结果，确认本机管理、强制加密、按登记应用准入、禁用 UPnP、DDX 和 NVENC 设置。不能据此判定驱动、捕获或编码可用。

## 隔离候选包

本机交付目录为 `cmake-build-workflow/handoff/`，二进制与日志不入 Git。代码提交为 `353f0ae1668947c9bc408ef3822823a2bd1dc7c6`，后续仅补测试和文档。媒体包如实记录 `sourceDirty=true`。构建时有未提交的交接文档和用户提供的未跟踪资料。保留原工作区和旧 Release 目录，另用 `cmake-build-j5-media` 生成本地开发件。未签名，不是三仓冻结发行版。回环测试端不得部署，两个实例候选包只能择一使用。

| 交付目录内的相对路径 | SHA-256 |
| --- | --- |
| `denbar-instance-desktop-win64.zip` | `fc4e4fe11467c1f766d9b6439aa825a4e3c2443d7b230bf5a896828e0f816ab5` |
| `denbar-instance-game-win64.zip` | `8aee6468f4bf6348a11a81c5b737c97109b7339b7c283a1ba2d08b74256e1a1b` |
| `media-658cd617086f/denbar-stream-353f0ae1-dirty-win64-dev.zip` | `658cd617086f4b937f90223d81f84fd58151c9c848265d32306841cdb547cdd0` |
| `media-658cd617086f/denbar-stream.exe`，单文件安装器 | `9cc2f89f83c92966e9b18518ddbed0b054cc161f095c08c02f3be25e535b4d5f` |

| 包内程序 | SHA-256 |
| --- | --- |
| 桌面版 `denbar-instance.exe` | `0255da3b8b4081b5dd4ebb713ccb2a03f60958bd0af16509276dedf03acdb89c` |
| 游戏版 `denbar-instance.exe` | `1b52e2deafa09e689406e5229957a59f8a384daeaac70062024050edc295d6d0` |
| 游戏版 `denbar-launcher.exe` | `224f63de233c50cbe6b669a11bdce9773e2dd4be03f85d692e9ceee9df75da0a` |
| 媒体运行程序 `denbar-stream.exe` | `38042b3b49f46a71deea2db34a3f6d02047bfc4cb34025df4bc7fd76b10524d5` |

从仓库根目录校验全部外层文件。各实例 ZIP 内还各有一份逐文件清单。管理凭据、证书、密钥、角色和单款游戏白名单均需由隔离主机的部署人员另行准备，不能打入安装包。

```powershell
& 'C:\msys64\msys2_shell.cmd' -defterm -here -no-start -ucrt64 -c 'cd cmake-build-workflow/handoff && sha256sum -c SHA256SUMS'
```

媒体编译复用了 `tools/denbar/develop.sh` 的 Release 配置、已锁定的 FFmpeg、JSON、NV Codec 头文件和本仓现有 Node 依赖。独立目录中构建 `sunshine` 和 `tools/all`，用 Vite 生成 Web 资源，按该脚本调用 CPack ZIP 与 `cmake/packaging/managed_installer/package.cmake`。未选择 WiX。日常干净工作区的标准入口为 `.\tools\denbar\develop.ps1 -Action Package -Variant Release` 和 `.\tools\denbar\develop.ps1 -Action Installer -Variant Release`。新构建须独立计算摘要。

## 本机模拟联调

用 `tests/denbar/instance_interop.py` 启动独立的测试实例进程和回环 mTLS WSS 网关，使用合成身份。只读角色预检成功，重复登记和服务端名称不匹配均被拒绝。两个进程启动周期内同一准备指令收到四次接收回执，观测到的最大等待为 2 毫秒。两次断线重连还验证了注册前拒收、结果丢失后回放、冲突拒绝和未执行恢复不能报成功。观察到 22 个 ping 和 2 个 health，健康停报超过 15 秒期间心跳继续。

另向已编译的测试实例投递资料包中的 `cmd.prepare`、`cmd.recycle`、`cmd.content`、`cmd.maintain`、`cmd.reboot`、`cmd.restore` 六种请求，各更换外层 ID 重放一次。每种收到两次接收回执，库中各留一条完成记录，零租约。前两种均因无实验能力而失败，后四种均明确报告未支持。AJV 2020 用 18 份 Schema 校验了 22 份随附样例和 127 帧实际收发。日志为 `cmake-build-workflow/instance-interop-published.log`。

这组测试在未协商能力时验证了拒单。以下开窗正例由本地授权接口替身驱动。另有十个新桌面会话依次模拟开局、撤权和复检，及仅替换游戏进程观测的游戏退出、崩溃和再开测试。没有连接实际 Java 服务器，也没有用这些数据计算三端通过率。

## Java 与盒子可复核的脱敏样例

下表摘录测试断言。它们是观察结果，不能作为实验网络报文使用。所有证书和授权材料均在本机临时生成。会话、租约、客户、启动和流代次使用代号表示。

| 关联对象 | 观察与顺序 |
| --- | --- |
| 主机 H，启动 B，媒体 M | 主机测试地址 `192.0.2.1`，盒子来源 `192.0.2.2`，入口 `LAB_DESKTOP`，安装版本 `1`。实际媒体服务端叶证书 DER 摘要与登记相同。控制台捕获和 GPU 用测试数据，输入用虚拟后端。本机检查 `persistent`、`inputReady`、`inputInitialized` 均为真，强制加密、无流、无已有授权。受管控制库与媒体信任库分离。 |
| 指令 C，会话 S，租约 L | 本次授权 120 秒、窗口上限 60 秒、角色 `desktop`。三次投递更换外层消息号，中间重新打开 SQLite 和控制器，模拟启动标记保持一致。共三次回执、一次开窗 POST、一次 `window_open`。第一次 `cmd.result` 成功时尚未握手。 |
| 盒子 K | 测试网来源在测试传输边界映射到回环，实际使用临时监听端口。完成原生四阶段握手，匹配唯一客户 U、已启用、无直连来源、角色及证书一致。仅一次 `authorized`。真实 `/applist` 只列出 `"7608024"`。 |
| 收局 R | 投递两次，共一次原 S 的 DELETE 和一次原 U 的 unpair。持久列表为空，重载后 K 访问 `/applist` 得到 GameStream 状态 401。未启动实际应用、流、键鼠或手柄。 |
| 模拟流 F | 另用模拟控制连接和视频发送状态核对 `CLIENT_CONNECTED` → `FIRST_FRAME`。先后来源为 `enet_control` 与 `complete_video_send`，同一代次不重复。无盒子呈现证据。 |

对应的回环套件为 `DenbarPairingWindowWire.InstanceReplayAcrossRestartOpensOneRealWindowThenDeniesOldClient`。回环只替换地址和外部依赖，使用本仓真实 HTTPS、CSRF、原生握手、证书授权、落盘和拒绝逻辑。

### 故障与回执样例

| 模拟故障 | Windows 观察结果 | Java 待复核 |
| --- | --- | --- |
| 外层 ID 换新、内容冲突或准备超时 | 相同命令读原结果。冲突拒绝，不改已存结果。超时或确认迟到不得再次开窗。 | 用原 `commandId` 关联结果，迟到回执不能使已经结束的会话恢复。 |
| 原 S 的关窗响应丢失，进程重建 | 原局专用查询确认窗口已消失，全程一次 DELETE。仍须对 U 撤权并独立检查旧证书拒绝。普通路由 404 不提供有效证据。 | 未收到完整清理证据前保持停派。 |
| 关窗明确返回 503 | 原 S 的窗口仍存在，核对身份再重试。两次 DELETE，一次成功，只撤销一次 U。原失败指令重放仍为失败。 | 分开核对指令结果和后来补齐的清理证据。 |
| 撤权 503、`status=false`、写盘失败或断线 | 拒派，原 UUID 不变，不清空其他信任。丢失回执后仍需核对持久状态。无保档结论不调用全局关闭。 | 不得依靠 `ping`、服务运行状态或空窗口恢复资格。 |
| 缺启动器、错版本、错误入口或真实游戏进程未确认 | 缺启动器覆盖 `503 game_launcher_unavailable`。进程未确认时不报游戏首帧，未匹配本局前不消费启动许可，失败不退到桌面。 | 游戏局失败后不下发桌面目标。 |

## 三端验收待办

| 关口 | 所需对端、起点与证据 |
| --- | --- |
| J0、W1 | Java 会话提供提交号、批准的实例端资料、脱敏样例摘要、隔离协商方式、收局触发和回执顺序。由该会话运行 `scripts/dev-interop.sh instance`，确认默认回环边界。保持 ping 并停报 health 超过 15 秒，Java 核实新单被挡且在局未被立即回收。 |
| J1（T07～T08） | S2、W2、B2 固定同版。先禁派，只打开页面和点击开始均应无准备、无窗口、无媒体，取消排队确认终态。恢复资格重新点击，一次开窗，原生握手、实际声画与键鼠，退出后核对旧证书拒绝，D1 保持停派。 |
| J2（T12～T13） | S3、W3、B3 对齐。由同一测试者从云桌面开始十个新局，核对每局唯一 ID、单次收尾、零残留。覆盖撤权 503、磁盘不可写、重启、迟到回执、信令丢失和受控复检。不能以旧版系统还原成功代替复检。 |
| J3（T17～T18） | J2 后才准在指定测试机切换隔离游戏构建。S4、W4、B4 使用独立游戏入口和已登记的唯一游戏安装。核实角色互斥、真实游戏进程、实际操作、退出再开及崩溃。启动失败不得交付桌面。 |
| Q17 | 另记盒子接入前游戏、采集、编码首帧和输入自检的独立证据。目前媒体依赖原生启动和 RTSP 会话，未取得这组证据，不能签为正式 V4。 |
| J5（T19～T23） | 记录三仓完整提交、样例与各端构建摘要。排空并验证撤权后，按冻结版本重验十局桌面、游戏和故障回退。未知档案原样保留并隔离。 |

本轮没有操作在用样机、安装服务或驱动、执行真游戏、代跑 Java 仓脚本或向外推送。恢复参考点为原直连 `362545b6` 和上机前单独保留的部署版本，必须先确认已排空和撤权。
