# J0 与 J1 桌面联调交接

[当前实例接入与离线回放](instance-r1.md)采用 Java 交接的 r1 资料。下文对应的[历史构建与验证](j1-validation.md)保留当时的现场观察和候选摘要。给 Java 和 RK3576 的历史资料范围见[两端说明](j1-peer-brief.md)。

本次以盒子代码 `32c18f7`、交接 `05addf0` 为协调点。这里只交付 Windows 侧可独立核验的资料。J1 的入口固定为 RK3576 盒子 → PC → 云桌面 → 开始。打开页面无申请，Windows 无启动按钮。独立实验池、派发开关与公共协议均归 Java 负责人管理。J2 真机十局通过前不启用游戏。

## 版本与现场观察

| 项目 | 2026-12-18 UTC 只读核对结果 |
| --- | --- |
| 现场机器 | Windows 10 家庭版 22H2 x64，19045.7807。RTX 5070 12 GB，驱动 32.0.16.2114。活动信号 3840×2160，159.975 Hz，RGB 8 bit SDR，桌面可见。尚未用普通合成账号采到 DXGI 桌面帧。 |
| 现场媒体 | 服务自动启动且运行，存在媒体进程。02:15 核对的媒体 PE 产品版本 `0.0.0-89abc612-dirty`，108412436 字节，SHA-256 `48e0845348acdd502cf1c057d97ec7724e2628b154bd04cd08d95be6961a8530`。这是进程对应的媒体文件摘要，不能用于验证同名安装器。 |
| 现场清单 | SHA-256 `a3c85061c74c6bd919dd715c1c520d1743c551f14fa9b78b8b79e66b90ef50f8`，源提交 `89abc6125d6d51c6ccff347478a08ddec1574d59`，含未提交改动。未见实例服务或实例进程。该媒体缺少 `/api/denbar/instance-state`，无法完成新版预检。 |
| 公开发现 | 01:24:55 的 HTTP 200 响应返回与目标相同的 LocalIP，实际 HTTP 47989 和 HTTPS 47984，后者可做 TLS 1.3 握手。媒体叶与先前留存的公开叶相符。仍须在主机上与受保护的叶核对。主机、公钥摘要和地址通过受控登记渠道核对，示例中全部替换。 |
| 编码与加密 | `ServerCodecModeSupport=786689`，含 H.264 与 HEVC 能力位。`MaxLumaPixelsHEVC=1869449984` 是声明值。GPU 整机编码占用、TLS 握手、活动桌面均不能证明 NVENC、特定会话的音视频加密或实际档位。 |

现场仅观察公开媒体信息和现有部署，未开窗、配对、重连、启停服务或变更派发。历史直连结果或其他 GPU 的回环测试不能作为 J1 证据。

## 登记与身份复核

[登记表](j1/media-registration.example.json)、[本地配置模板](j1/instance.example.json) 和 [旧角色样例](j1/role.example.json) 用文档网段、非默认端口及合成身份。旧角色样例不能用于 r1。现行 [instance 形状模板](r1/role.template.json) 也没有有效端口。登记表仅供人工对照，Windows 管理身份只在本机配置。

| 资料 | 来源与拒绝条件 |
| --- | --- |
| `assetId` ↔ `hostId` | Java 资产台账确认一对一映射，媒体 UUID 取受保护的主机标识。逐字比对 HTTP `/serverinfo` 的 `uniqueid`，再在固定叶的 HTTPS 会话核对同一主机。不得用资产号、网卡号或客户 UUID 代替。 |
| `privateIp`、`httpPort`、`httpsPort` | 本机活动 IPv4、媒体进程监听、受保护配置和 [serverinfo](j1/serverinfo.xml) 的 `LocalIP`、`ExternalPort`、`HttpsPort` 四方核实。禁止沿用旧目标、默认值、重定向和跨主机启动地址。示例端口仅供解析测试。实际受管构建仍要求本机管理口固定可用。 |
| `mediaSha256` | 从本机受保护的媒体服务端叶取证书 DER 字节计算 SHA-256，逐字节核对实际 HTTPS 连接呈现的叶。使用 64 位十六进制，大小写归一。严禁仅凭首次网络发现自动信任或对 PEM 文本、证书链、SPKI 求摘要。 |
| `boxSource`、`clientSha256` | 受控探测期间在 Windows 关联媒体进程、监听端口和已建立连接的对端 IPv4。需与 Java 本局可信来源一致。由盒子预登记 Moonlight 客户叶 DER SHA-256，原生配对后复核本局客户列表。发现主机自身地址、代理、来源变化或摘要不符即拒绝。 |
| 目录与启动 | 只准 `LAB_DESKTOP → desktop → "7608024"`。授权后 [applist](j1/applist.xml) 必须唯一。[launch](j1/launch.xml) 取 `gamesession=1` 及原主机的 `rtspenc://` 地址，继续核对加密 RTSP、控制通道 v2、音频及视频协商。公开 HTTP 的 `PairStatus=0` 不能判断某证书是否已获授权。 |
| `LAB_1080P60` | 实机同一会话确认 HEVC、1920×1080、60 fps、20000 kbps，请求参数、编码器实际设置、发送帧及盒子解码呈现分别留证。预算调整后的实际码率需另记。尚未实测，Java 尚未登记，不得发此档。 |

全新受管镜像的默认候选为 2560×1440 300 fps 和 3840×2160 60 fps。策略按精确组合准入，不自动允许 1080p60。先检查现有主机策略，避免将历史保留的低档位当作所有机器的默认值。独立的[本机实验配置](j1-desktop-profile.example.json)是原有媒体策略格式的单个 profile，限 DDX、硬件 NVENC 和一项 HEVC 1920×1080 60 fps，上限 20000 kbps。其 `Experimental` 标记不能用于发证。这份配置不改变安装默认值，不是 Java 档位。只供负责人批准后在隔离镜像上测量。切换前禁派、排空并保留原活动策略，按现有配置事务核对当前 revision、重启和回退结果。正式登记前禁止对盒子下发 `LAB_1080P60`。

只读复核脚本在目标 Windows 本机执行，变量由操作人从获准台账取得。无需管理凭据，默认隐藏地址、UUID 和叶摘要。`-ShowPublicIdentity` 只用于本机受控比对。没有同一进程的已建立连接时 `boxSourceObserved=false`，不从期望值补齐。`hevc1080p60At20000` 的 `configured_only` 只说明磁盘策略中有对应候选，`not_configured` 表示配置不符，`unknown` 表示未核实。仍需确认进程已加载同一修订。该脚本不判断可派发性。

```powershell
.\tools\denbar\j1-evidence.ps1 -AssetId $asset -MediaIPv4 $localV4
.\tools\denbar\j1-evidence.ps1 -AssetId $asset -MediaIPv4 $localV4 -BoxIPv4 $expectedPeer -ShowPublicIdentity
```

证书轮换或重新生成主机标识前，由负责人禁派并排空，核实旧局撤权和无残留。记录变更原因，重新核对受保护来源和监听，Java 更新资产映射与固定叶，盒子核对新目标并拒绝旧叶。客户叶轮换也要撤回旧授权、重新预登记。任何一方仍使用旧映射时保持隔离，不回退为自动接受。

## W1 与 W2 验证顺序

现行 [instance-access-r1](instance-r1.md) 为 v0.1、`v=1`，含 18 份 Schema 与 22 份实例样例。`lab.hostEvidence`、`lab.prepareContext`、`lab.pairingReport` 与 D1 人工复核只在隔离测试中使用。实验子协议待批准，现行 v1 连接拒绝实验准备，无开窗旁路。

1. 单独保护并持久化实例命令库和受管媒体信任，不复用原直连状态。校验获准的本端角色与三个证书材料引用。主机证书主动连接 `gateway.instanceUrl` 指定的 `mTLS WSS /ws/instance`，提交资产、IP、GPU、版本、安装项和最近完成命令。注册后每秒 `ping`，每五秒和状态变化时 `health`。健康缺失时 Java 需验证新单被挡且在局保留。媒体进程、普通账号捕获、输入、持久化、残留和信任均需独立自检。
2. `cmd.prepare` 先持久化非敏感关联和带密钥的内容摘要，五秒内 `cmd.ack`。原 `commandId` 换信封或跨重启只取原记录，冲突拒绝。已完成命令只回历史结果，不据此恢复授权。重启中断的开窗先核对原局，当前启动不符即冻结。按 `commandId + sessionId` 校验租约、启动标记、主机及媒体代次、入口版本、来源、客户叶与截止。保留原始 26 位 ULID，不传 `attemptId`。
3. 只在本机固定管理叶并认证，`GET /api/csrf-token` 后变更带 `X-CSRF-Token`。`POST /api/denbar/pairing-window` 仅提交 `sessionId, address, pin, ttlSeconds, entryType`。四位数字字符串保留前导零，无日志。来源为 Windows 观测到的盒子地址，角色明填 `desktop`。取 120、授权上限及剩余整秒的最小值，少于一秒拒绝。提交前先记保守绝对截止。
4. `201 waiting` 仅表示开窗。`window_open` 与截止获确认后才回准备成功，预算 90 秒。此时 Java 可下发目标，无需等配对。超时、409 或回报丢失先查原局，禁止再开或延长。替身[脱敏审计样例](j1/desktop-audit.example.json)记录三次投递、一次重开数据库、一次开窗。
5. 原生握手后 `GET /api/denbar/pairing-window?sessionId=…` 核对 `paired`、角色与非空 UUID。`GET /api/clients/list` 仅一条 `named_certs`，会话、UUID、`enabled=true`、角色及预登记客户叶全部匹配且无直连来源，才能报 `authorized`。实例事件按同一串流编号记录 `CLIENT_CONNECTED` 来源 `enet_control`，随后 `FIRST_FRAME` 来源 `complete_video_send`。盒子另证屏幕、测试音、拖动窗口与键盘输入。
6. D1 仅人工复核一次，持久隔离，不自动再派。D2 的 `lab.cleanup` 与 `lab.recheck` 需要另一轮协议及资格确认。不能伪造 `cmd.restore` 成功。

## 退出与故障对照

| 场景 | 处置与复验 |
| --- | --- |
| 正常退出 | 对原局收局命令落盘并回执，冻结入口 → `DELETE /api/denbar/pairing-window` 只带原 `sessionId` → `POST /api/clients/unpair` 只带原 `uuid` → 成功状态、持久化和列表消失 → 旧客户实际重连被拒 → 流为零且输入空闲。只在核实原入口归属、无保档要求及无残留后调用一次 `POST /api/apps/close`，复读入口为零。人工核对结果，仍保持停派。 |
| 配对中止 | 失联或过期即冻结，查原窗口并关窗。复读原窗口和列表，若出现本局授权则接续定向撤权。没有客户时也要证明窗口消失和流、输入均空闲。 |
| 关窗撞上授权 | 关窗前后查询窗口与列表，媒体同时冻结原局授权。只按可证明属于本局的唯一 UUID 撤权。重新加载信任后仍须实际拒绝旧证书。仅窗口 404 不能证明撤权。 |
| 失败或未知 | 503、`status=false`、落盘失败、迟到、丢响应、归属不明均隔离。核对原 UUID 与持久状态后再重试，未确认前不得报回收成功。禁止清库、杀未知应用或删除未知存档。 |

[27 个用例与回归测试对应表](j1/cases.tsv)涵盖成功和拒绝。用[构建与测试命令](instance-handoff.md)生成本次完整 GoogleTest UTF-8 日志，再在仓库根目录运行下列命令。校验器按日志中的通过记录交叉核对，不接受只有测试名称的清单。输出 JSON 只从通过的测试 XML 中提取白名单字段，拒绝覆盖旧文件。

```powershell
$msys = 'C:\msys64\msys2_shell.cmd'
& $msys -defterm -here -no-start -ucrt64 -c 'cd cmake-build-denbar/tests && ./test_sunshine.exe --gtest_filter=DenbarPairingWindowWire.InstanceReplayAcrossRestartOpensOneRealWindowThenDeniesOldClient --gtest_output=xml:../../cmake-build-workflow/j1-active.xml'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe tests/denbar/j1_samples.py cmake-build-workflow/j1-full-utf8.log --transport-xml cmake-build-workflow/j1-active.xml --transport-out cmake-build-workflow/j1-loopback.json'
& $msys -defterm -here -no-start -ucrt64 -c 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests/denbar/j1-evidence.Tests.ps1'
```

回环端使用一次性本机证书、临时信任库和可重开的命令库，只有测试构建可替换采集源。盒子来源只在测试套接字边界从文档地址转成回环。实际操作了 HTTPS 管理认证、原生配对、加密启动与恢复、RTSP DESCRIBE 和 ANNOUNCE、ENet 控制连接、音频密文核对和视频数据报认证解密。合成音视频标记通过真实发送队列，未采集用户桌面，未调用真实编码器。第一次连接和首帧取自同一 runId。撤权后从磁盘重载信任，重新建立客户连接，分别验证应用目录与受保护发现均返回 XML 401。不得向其他端发送原始测试日志或完整测试 XML。

## J1 开始条件与回退

负责人固定 S2/W2/B2 的提交、摘要、能力协商和样例版本，确认独立实验池、同一 UTC 时源、一台可重置主机与一台 RK3576、普通合成账号、IPv4 直达、无旧窗口或授权、无流、输入空闲。先禁派保留网络可达。仅进入页面时无申请，点击开始也无准备、窗口或媒体。取消队列并确认终态后，负责人恢复资格，再点一次开始。记录一局、一条有效准备、一个窗口、一个客户，以及双方各自的媒体证据。退出后从盒子用旧叶重连验证拒绝，D1 完成后负责人保持停派。

若需回退，负责人先禁派、排空、冻结，复验原局撤权与无残留。仅在证据齐全时撤下实例并按[受管回退](windows-service.md)恢复留存版本。保留命令记录、原直连信任和未决档案。归属或证据未知则隔离，不覆盖信任库，不更改共享设备。
