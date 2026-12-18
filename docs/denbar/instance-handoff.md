# Windows 实例交接与隔离联调

当前接入以 [instance-access-r1 与 D1 离线回放](instance-r1.md)为准。桌面真机条件见 [J1 登记与验收](j1-handoff.md)。以下保留早期资料的对照摘要和服务部署设计，当前 v1 窗口只运行回环模拟端。

## J0 早期资料基线

本仓基线 `362545b6`，Windows x64，MSYS2 UCRT64。按负责人放在仓库根目录的三端 ZIP 只读核对。该包发布了文档 v0.1 和整数信封 `v=1`，没有 Java 仓提交号、实验能力协商方式、已批准的实验样例或运行证书。不得从提示词推断线上报文。

| 资料 | SHA-256 |
| --- | --- |
| 资料包原始字节 | `b2adf03819084defca1d1d1faae529f620ff5fc50e5ab935edade7e441e6f1ff` |
| 实例 Schema，18 份 | `0a53f14ce667c5994f4dc8646201c5c3438dc8bb8b056de47e0711d39747536d` |
| 实例样例，22 份 | `d847fb8518743c9610fda1c6d406882665f29a8c73a1a71af1c625af2329f0b9` |

目录摘要按包内完整文件名升序，将每个原文件的 SHA-256 小写十六进制、两个空格、正斜杠完整路径和 LF 串联，再对 UTF-8 字节取 SHA-256。示例只读回放，不用于真实开局。

RK3576 盒子的 PC 界面打开「云桌面」时无申请。点击「开始」才向 Java 申请。Windows 只从主机 mTLS 连接收令，盒子无管理访问权。禁派时由 Java 确认无准备指令，已排队则取消并核对终态。分配失败不能转直连。先保持原直连配置和授权不变，另备可重置的持久镜像、空信任库、普通控制台账号与合成用户。不要在已有直连的同一运行实例上试验。

## W1 构建与验证

在仓库根目录运行以下 PowerShell 命令。先运行 `uv sync --locked`。媒体工作流内部使用 UCRT64。构建实例时复用该工作流校验过的 JSON 头文件。独立构建不会修改已有的媒体安装器、SCM、防火墙、设备或信任库。

```powershell
.\tools\denbar\develop.ps1 -Action Test -Variant Tests
$msys = 'C:\msys64\msys2_shell.cmd'
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance -G Ninja -DCMAKE_BUILD_TYPE=Release -DDENBAR_LAB_GAME=OFF -DDENBAR_TEST_PEER=OFF -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance -j1 && cmake --install cmake-build-instance --component DenbarInstance --prefix cmake-build-instance/candidate'
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance-peer -G Ninja -DCMAKE_BUILD_TYPE=Release -DDENBAR_TEST_PEER=ON -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance-peer -j1'
$env:DENBAR_NATIVE_NODE = (Get-Command node.exe).Source
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe tests/denbar/instance_interop.py cmake-build-instance-peer/denbar-instance-test-peer.exe *RK3576*zip'
& $msys -defterm -here -no-start -ucrt64 -c 'for name in service-image direct-desktop service-credentials service installer-image verify-install session-statistics backup-acl recovery-acl single-file; do powershell.exe -NoProfile -ExecutionPolicy Bypass -File "tests/denbar/$name.Tests.ps1" || exit 1; done'
uv run --locked lb-update-clang-format
```

上述 `instance_interop.py` 保留早期无能力拒单回归。v1 模拟执行器使用 [r1 操作说明](instance-r1.md)中的 `instance_access.py` 和显式开关。回环测试端仅接受 `localhost` 或 `127.0.0.1`，连接固定到 IPv4 回环，保留原 TLS 名称。它不注册系统服务，也不能读取已安装媒体的管理凭据。只有 Java 会话负责开启现行 v1 窗口并核实健康满 15 秒失效时停止派新单、保留原局。

## 服务身份与故障处理

`denbar-instance.exe` 作为独立的 Windows 服务运行。由受控部署人员在隔离机上准备受保护的程序目录和 `%ProgramData%\DenbarInstance`。仅 SYSTEM 和管理员可写，密钥、凭据和数据库只有这两类主体可读。正式使用前在受保护目录一并核验和部署 UCRT64 运行时、OpenSSL 和 SQLite 依赖。服务需以 LocalSystem 读取已登记的本机凭据并用活动用户令牌执行一次性 DXGI 检查。不要以管理员身份玩游戏。

| 本地文件 | 来源与用途 |
| --- | --- |
| `role.json` | 严格读取 instance 角色与 `gateway.instanceUrl` 全址，路径为 `/ws/instance`。`denbar-instance.exe --check-role` 核对角色和引用文件，不连接、不登记、不回显内容。 |
| `rootCertificate`、`host.certificate`、`host.privateKey` 引用文件 | 按角色文件所在目录解析。分别为网关信任锚、主机证书链、配对密钥。主机叶 CN 与资产精确相等，验证网关证书链与名称。媒体身份独立。 |
| `instance.json` | 受保护的本机运维登记项。资产与媒体 UUID 分别核对。叶证书固定值从受保护配置离线取得。字段见下表。 |
| `commands.db`、`journal.key` | 专用本地数据库和单独的随机 HMAC 密钥。只在首次登记由管理员执行 `denbar-instance.exe --enroll`。不接受重复初始化。普通启动缺库、库损坏、密钥不符或已占用时拒绝运行。 |

通过 SCM 注册的服务名为 `denbar-instance`，可执行文件使用带引号的完整路径，服务不接受外部请求。现有 `DenbarStream\deployment.json` 提供媒体安装路径及管理凭据目录。实例先核验本机 HTTPS 服务端叶证书 DER SHA-256，再向固定的 `https://127.0.0.1:47990` 发送 Basic。变更前取 CSRF 令牌。禁用底层自动重发。无 GPU 采样或未知流状态时停报健康并使自检失败，心跳独立继续。控制台检查要求指定普通用户、默认输入桌面和实际 DXGI 桌面帧。单 GPU、主输出是本次隔离构建的检查范围，驱动能力和屏幕反馈另行实测。

业务指令按 `commandId` 去重。确认接收前提交关联键和规范化已知字段的 HMAC，完成后先落结果再回传。外层消息号不参与去重。多个命令不能共用同一准备会话。禁止把 PIN、口令、密钥、令牌、签名 URL、原始信封或异常正文写到日志或命令库。不要删除数据库或从旧快照覆盖它。

网关连接、主机采样和租约检查分开运行。失联后关掉尚未使用的窗口，已授权的原局仍受硬截止约束。重启或网关退避时，本机仍可根据已持久化的身份撤权。失败时按原 UUID 复核并重试，绝不借此关闭未知应用或自动复用。Windows 自检会核实信任文件的替换权限、共享锁、暂存目录和剩余空间。真正提交授权和撤权时再核对原信任状态。清理证据或其确认未能写入时仍保持隔离。

| 本机登记字段 | 来自何处及如何复核 |
| --- | --- |
| `assetId`、`privateIp`、`gpuModel`、`desktopVersion` | 合成资产与安装清单。地址必须属于本机活动网卡，型号与 NVML 实测相同。缺实测温度或利用率不伪造数值。 |
| `hostId`、`mediaSha256` | 盒子登记的 GameStream 主机 UUID 和媒体进程实际加载的叶证书 DER SHA-256。与管理端身份分开核对。 |
| `httpPort`、`httpsPort` | 显式登记实际媒体监听端口，必须与发现响应和本机自检一致。请勿用默认值补齐。 |
| `managementSha256` | 本机管理 HTTPS 叶证书的 DER SHA-256。两个摘要都用 64 位十六进制，无冒号。 |
| `boxSource`、`tester`、`userSid` | 本机看到的盒子 IPv4、隔离测试者代号及普通 Windows 游戏用户 SID。只允许该用户的活动控制台。来源不可填主机地址或回环。 |
| `residueRoots` | 合成账号本单允许使用的测试档案、下载与临时目录的绝对路径数组。仅允许已登记的本机固定盘空目录。缺失、不可读、非空或经过重解析点即拒绝。检查不遍历或删除玩家数据。它只证明列出的目录，无盘还原及任意用户配置的清洁性不在本次证据内。 |

### 隔离主机的待执行命令

仅在确认主机可重置、封禁新单、无直连授权且备好单独的持久配置后，核验候选包和身份资料。将一个候选包的内容放在受保护的 `%ProgramFiles%\denbar-instance`，普通用户仅可读和执行。人工核对 `%ProgramData%\DenbarInstance` 权限，确保其他账号不能替换登记或读取秘密。以下是首次登记的管理员命令。重启、重装和升级均不得再次执行 `--enroll`，保留原数据库与密钥。

```powershell
$image = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'denbar-instance\denbar-instance.exe'
& $image --check-role
if ($LASTEXITCODE) { throw 'Invalid instance role' }
& $image --enroll
if ($LASTEXITCODE) { throw 'Enrollment failed' }
New-Service -Name denbar-instance -BinaryPathName ('"' + $image + '"') -StartupType Manual
sc.exe sidtype denbar-instance unrestricted
if ($LASTEXITCODE) { throw 'Service SID unavailable' }
Start-Service -Name denbar-instance
Get-Service -Name denbar-instance,denbar-stream
```

普通游戏用户可在活动控制台单独运行同一程序的 `--capture-probe`，退出码 0 表示当时确实取得一帧 DXGI 桌面。服务状态、桌面捕获、编码、输入后端初始化、键鼠反馈和屏幕呈现分别记录。禁止用一个结果代替其他项。该命令不保存桌面图片。

## W2/W3 本地行为和两端交接

`lab_t` 是本进程的测试接口。下表是同一组合成会话的脱敏观察要点，仅供对齐行为，不定义实验信封。业务命令仍用 v1。Windows 不生成盒子的 `attemptId`。

| 阶段 | Java 可核对的证据 | 盒子侧动作 |
| --- | --- | --- |
| 预检 | 当前启动标记、登记资产、媒体 UUID、服务端证书摘要、进程代次、入口及版本、控制台帧、输入、残留和空闲状态。只读本机 `GET /api/denbar/instance-state` 与客户列表。 | 页面打开无请求。点击「开始」发 `session.start`。 |
| 准备 | `cmd.prepare` 落盘 → `cmd.ack` → 用原命令与会话查上下文 → 一次开窗 → `201 waiting` → 保守截止及 `window_open` 确认 → `cmd.result`。上限 90 秒。 | 仅在 Java 下发本单目标后发起原生配对。 |
| 授权 | 窗口 `paired` 与唯一客户同一 UUID。会话名、角色、启用状态、预登记 DER 摘要全部相符且没有直连来源，才能报 `authorized`。 | 用本机证书确认 `/applist` 只有授权 ID。拒绝另一角色的启动与恢复。 |
| 串流 | 同一媒体进程、入口归属、证书和运行编号下按序记录 `CLIENT_CONNECTED`、`FIRST_FRAME`，来源分别为 `enet_control` 和 `complete_video_send`。 | 独立记录画面呈现、声音、键鼠和退出结果。 |
| D1 收局 | 离线 `revoke` 立即冻结连接和输入，按原会话关窗，消除竞态，按原 UUID 撤权。持久列表无残留、旧证书被拒、流和输入均停后确认 `revoked`。收到 `cmd.recycle` 才核实归属与保档、关闭原入口、人工复核，继续检查 `closed`。 | 原证书复连实测应拒绝。无此独立证据不得判定已撤权。 |
| 再开 | 首次失败结果保持不变。按原 UUID 核账，另报分项清理证据。D1 保持停派。D2 收到指定会话、原租约、同一启动与同一测试者的复检要求后才重新检查。 | 新开局使用新会话。禁止跨用户复用或转入原直连配置。 |

配对窗口用原 26 位 ULID，TTL 取授权剩余整秒、批准上限和 120 的最小值。小于 1 秒拒绝。开窗响应不清楚就查原局并隔离，不延长，不重发 POST。关窗 404 不能证明撤权。明确的 503 或 `status=false` 必须按原 UUID 修复核账。若撤权响应丢失，须核对已发出的撤权记录、持久空列表及独立旧证书拒绝证据。断开信令后冻结未用邀请，原局不得越过授权期限。未知归属、存档或真实残留均保留，禁止一键清空。待 Java 负责人确认最终收局触发、分项清理回执与结果顺序。

盒子仅使用分配的媒体地址和受信媒体身份。本镜像默认 TCP 47989、47984、48010，UDP 47998、47999、48000。管理端口 47990 仅限主机回环。边界 ACL 由隔离环境的网络负责人按单放行和撤销。桌面 `LAB_DESKTOP → desktop → "7608024"`，游戏 `LAB_GAME_01 → game → "1811640719"`。不得用信令证书代替媒体证书。

## W4 隔离游戏构建

```powershell
& 'C:\msys64\msys2_shell.cmd' -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance-game -G Ninja -DCMAKE_BUILD_TYPE=Release -DDENBAR_LAB_GAME=ON -DDENBAR_TEST_PEER=OFF -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance-game -j1 && cmake --install cmake-build-instance-game --component DenbarInstance --prefix cmake-build-instance-game/candidate'
```

J2 通过前只构建，不切换样机。独立游戏入口才可消费许可。由管理员在同一受保护目录预装 `denbar-launcher.exe` 和 `game.json`。白名单严格只含四项，`gameId` 固定为 `LAB_GAME_01`，`version` 为已批准版本，`relativeExe` 为 Program Files 下正斜杠相对路径，`sha256` 为实际游戏 EXE 摘要。未随包指定游戏，不得用任意程序替补。启动器不接收参数。服务端在验证本局客户后才生成一次性代次，核实管道客户端、父媒体进程、普通用户令牌、路径权限及文件摘要，用用户身份创建游戏，无脚本或客户端命令行。

进程证据为代次、PID 和 Windows 创建时间。启动器先退仍持续核对原进程句柄。真实退出码不为零会保留异常退出证据，只发送一次 `GAME_EXITED`。主动停止与自然退出共用冻结和回收路径。无保档要求才能请求正常关闭，不强杀未知进程，不降级桌面。缺少启动器时本机配对接口返回 `503 game_launcher_unavailable`。

Q17 另记。现有 `src/nvhttp.cpp` 的 `launch` 在原生请求后执行应用入口，`src/rtsp.cpp` 在 ANNOUNCE 后配置串流，`src/stream.cpp` 的发送证据来自实际会话。接入前的 DXGI 探测不能证明本单游戏已启动、编码首帧已完成或盒子输入已生效。未取得独立证据时只能列作隔离演示，不能作为 V4 正式发证依据。

## 交付限制与回退

目前已发布的通道仅支持 v1。未协商实验能力时拒绝实验准备，未执行的恢复、重启、维护、内容操作不回成功。实验动作只在进程内替身使用。待负责人同步 Java 提交、能力协商、开窗及收局触发和回执样例后，才能启用隔离实验通道。没有这些信息不能把回环演练作为接单版本。

回退先禁派并冻结原局，按原会话关窗并按原 UUID 撤权。核实持久信任库无该记录、旧证书不能重连、无活动流与手柄、原入口已关，保留未知残留和任何未决档案。证据不全则保持隔离。核对完成后停用独立实例进程，恢复已保留的点对点环境。参考[媒体服务的受管回退说明](windows-service.md)。切勿覆盖本机当前信任库或自动改连固定地址。
