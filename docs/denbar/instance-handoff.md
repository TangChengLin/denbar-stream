# Windows 实例交接与隔离联调

## J0 对照基线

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
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance -G Ninja -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance -j1'
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance-peer -G Ninja -DDENBAR_TEST_PEER=ON -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance-peer -j1'
$env:DENBAR_NATIVE_NODE = (Get-Command node.exe).Source
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe tests/denbar/instance_interop.py cmake-build-instance-peer/denbar-instance-test-peer.exe *RK3576*zip'
& $msys -defterm -here -no-start -ucrt64 -c 'for name in service-image direct-desktop service-credentials; do powershell.exe -NoProfile -ExecutionPolicy Bypass -File "tests/denbar/$name.Tests.ps1" || exit 1; done'
uv run --locked lb-update-clang-format
```

回环测试端只允许 `127.0.0.1`，使用临时生成的 CA 和两端测试身份。最后一个 ZIP 参数可省略，省略时不做 AJV 2020 校验。提供 ZIP 时需仓库现有的 Node 依赖。回环测试端没有服务入口，禁止部署。测试检查握手、分离的心跳与健康时钟、缺能力拒绝、进程重启和命令重放。Java 会话另行运行 `scripts/dev-interop.sh instance`，默认仅可在同机回环验证。Java 负责核实停报健康超过 15 秒时暂停派新单、现有局不因停报立即清除。当前测试未替代这一步。

## 服务身份与故障处理

`denbar-instance.exe` 作为独立的 Windows 服务运行。由受控部署人员在隔离机上准备受保护的程序目录和 `%ProgramData%\DenbarInstance`。仅 SYSTEM 和管理员可写，密钥、凭据和数据库只有这两类主体可读。正式使用前在受保护目录一并核验和部署 UCRT64 运行时、OpenSSL 和 SQLite 依赖。服务需以 LocalSystem 读取已登记的本机凭据并用活动用户令牌执行一次性 DXGI 检查。不要以管理员身份玩游戏。

| 本地文件 | 来源与用途 |
| --- | --- |
| `role.json` | 仅取实例端 `gateway.instanceUrl`，路径必须为 `wss://<host>[:port]/ws/instance`。先执行 `denbar-instance.exe --check-role`，不连接、不回显、不读其他文件。 |
| `gateway-ca.pem`、`host.pem`、`host-key.pem` | 获准的网关信任锚、实例证书链及受保护的主机密钥。验证网关名称，不使用媒体证书替代信令身份。 |
| `instance.json` | 本机运维登记项 `assetId`、`privateIp`、`gpuModel`、`desktopVersion`、`hostId`、`managementSha256`、`userSid`。资产与媒体 UUID 分别核对。叶证书固定值从受保护配置离线取得。 |
| `commands.db`、`journal.key` | 专用本地数据库和单独的随机 HMAC 密钥。只在首次登记由管理员执行 `denbar-instance.exe --enroll`。不接受重复初始化。普通启动缺库、库损坏、密钥不符或已占用时拒绝运行。 |

通过 SCM 注册的服务名为 `denbar-instance`，可执行文件使用带引号的完整路径，服务不接受外部请求。现有 `DenbarStream\deployment.json` 提供媒体安装路径及管理凭据目录。实例先核验本机 HTTPS 服务端叶证书 DER SHA-256，再向固定的 `https://127.0.0.1:47990` 发送 Basic。变更前取 CSRF 令牌。禁用底层自动重发。无 GPU 采样或未知流状态时停报健康并使自检失败，心跳独立继续。控制台检查要求指定普通用户、默认输入桌面和实际 DXGI 桌面帧。单 GPU、主输出是本次隔离构建的检查范围，驱动能力和屏幕反馈另行实测。

业务指令按 `commandId` 去重。确认接收前提交关联键和规范化已知字段的 HMAC，完成后先落结果再回传。外层消息号不参与去重。多个命令不能共用同一准备会话。禁止把 PIN、口令、密钥、令牌、签名 URL、原始信封或异常正文写到日志或命令库。不要删除数据库或从旧快照覆盖它。

## 交付限制与回退

目前已发布的通道仅支持 v1。未协商实验能力时拒绝实验准备，未执行的恢复、重启、维护、内容操作不回成功。实验动作只在进程内替身使用。待负责人同步 Java 提交、能力协商、开窗及收局触发和回执样例后，才能启用隔离实验通道。没有这些信息不能把回环演练作为接单版本。

回退先禁派并冻结原局，按原会话关窗并按原 UUID 撤权。核实持久信任库无该记录、旧证书不能重连、无活动流与手柄、原入口已关，保留未知残留和任何未决档案。证据不全则保持隔离。核对完成后停用独立实例进程，恢复已保留的点对点环境。参考[媒体服务的受管回退说明](windows-service.md)。切勿覆盖本机当前信任库或自动改连固定地址。
