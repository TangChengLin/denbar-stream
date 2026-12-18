# Windows 受管串流服务

RK3576 的受管桌面开局与媒体身份核验见 `docs/denbar/j1-handoff.md`。Windows 实例的 v1 模拟接入与 D1 离线回放见 `docs/denbar/instance-r1.md`。本页单文件安装不包含实例服务，离线验证无需安装或切换媒体服务。

## 单文件安装

Windows x64 主机只需接收发行目录中的 `denbar-stream.exe`。双击并确认 UAC 后，安装器校验内嵌 ZIP，把媒体程序、服务包装器和配置部署到受保护的版本目录，注册自动启动的 `denbar-stream` 服务，并在验证媒体进程和监听端口后报告成功。目标主机应已有活动桌面和 NVIDIA 驱动。

再次运行相同安装包时，健康且配置一致的运行中服务继续串流。新版本沿用受管配置和配对；运行中的服务需要先在业务侧排空，随后执行 `.\denbar-stream.exe /AllowStop`。排空并停止的服务可直接双击升级。回退到本机上一受管版本用 `/Rollback`，运行中回退同样需要 `/AllowStop`。恢复中断事务用 `/Recover`。使用 `/S` 可静默执行，运维脚本应等待进程退出并检查退出码。

若运维已手动停止服务，重复运行相同安装包或升级会保留停服状态。维护完成后，使用管理员 PowerShell 执行 `Start-Service denbar-stream`。

若使用 `84b050ec` 安装器升级时，安装与自动回退都报告 `AssociatedNetFirewallRule` 参数转换失败，请保留原位置的两个版本目录、备份和部署记录。在修复版安装器所在目录打开管理员 PowerShell，执行以下命令以恢复事务中记录的旧服务状态和配置。

```powershell
(Start-Process .\denbar-stream.exe -ArgumentList '/Recover' -Wait -PassThru).ExitCode
```

退出码为 0 后，再用同一个修复版安装器升级。升级前已停止服务的主机可直接双击。若恢复后旧服务正在运行，先排空，再传入 `/AllowStop`。

若旧安装器报告无法打开 `ns*.tmp\System.dll` 的元数据，请使用修复了 PowerShell 工作目录的新版单文件安装器。结束失败的安装窗口后，检查 `%ProgramData%\DenbarStream\transaction.json`。文件存在时先用新版执行 `/Recover` 并确认退出码为 0，文件不存在时可直接重试升级。

若恢复报告 `Non-administrator can modify or replace a protected object`，先在管理员 Windows PowerShell 中运行来自已核验分发包的 `diagnose-recovery-acl.ps1`。诊断脚本与 `service-core.ps1`、`service-runtime.ps1`、`service-image.ps1`、`service-credentials.ps1` 应来自同一个诊断包，或位于完整发行包的 `tools\denbar` 目录。脚本只读检查当前事务涉及的路径和访问控制项。把首条拒绝信息中的路径、SID、权限和继承标记交给维护人员，再决定对哪个对象采取措施。

受管 ZIP 与单文件安装共享部署记录。原生 MSI、旧 NSIS 或上游 Sunshine 注册的服务需要按下文迁移，先备份、排空并通过其原安装器注销，随后用 `.\denbar-stream.exe '/ConfigSource=D:\备份\config'` 导入保留的同机配置。

开发机运行 `tools\denbar\develop.ps1 -Action Installer` 构建单文件，输出路径为 `cmake-build-denbar-release/dist/managed/<提交及包指纹>/denbar-stream.exe`。Windows AMD64 发布任务把外壳与内层媒体文件一并按现有发布流程签名，再生成最终 SHA-256。

## ZIP 安装

完整解压新 ZIP 到普通工作目录。目标 RTX 30/50 主机需要 Windows、适配显卡的 Nvidia 驱动和有效桌面，
不需要 IDE、MSYS2、Python 或 Node。工具使用 Windows 自带 PowerShell 5.1，也支持 PowerShell 7。
请先验证 ZIP 外部 SHA-256 和来源；包内 denbar-package.json 用于逐文件校验，不是数字签名。

## 首次安装

首次部署前，先用普通游戏账号登录目标 Windows 的本地控制台，确认可见桌面且显示设备可用。在这个会话中双击单文件安装器，或运行 ZIP 根目录的 `Install-Denbar.cmd`，再通过 UAC 授权安装。安装过程如下。

1. 校验完整发行文件，检查同名服务、前台实例、端口和目录权限。
2. 将完整包复制到 Program Files 下的独立版本目录，并保护文件权限。
3. 备份同机完整配置，在受保护的候选配置目录生成服务镜像。私钥、凭据、已有配对和备份仅供 SYSTEM 与管理员读取。
4. 将 `tools/sunshinesvc.exe` 注册为 `denbar-stream`，显示名为 `denbar-stream`，使用 LocalSystem 账号，随 Windows 自动启动。
5. 由包装器在活动控制台启动 `denbar-stream.exe`，校验实际媒体 PID、父 PID、SYSTEM 令牌、控制台会话和监听端口，再提交受管部署记录。

若 Windows 尚无活动控制台，安装验证立即报告 `Log in to an interactive Windows desktop before starting capture.`，安装器进入事务回退。若已有控制台但媒体子进程或端口未就绪，验证最多等待 60 秒。登录控制台并排除显示或驱动问题后重试安装。若上次事务中断，先运行 `Recover-Denbar.cmd` 或单文件安装器的 `/Recover`。

已安装的服务随系统启动。包装器会先向 SCM 报告 Running，找不到活动控制台或无法取得会话令牌时，每三秒重试。包装器本身不会登录游戏账号。控制台可能仍停在 Windows 登录屏幕，另一个 RDP 会话也可能显示不同的桌面。接单前应确认游戏账号所在的控制台桌面可捕获、输入可用，并用盒子验收首帧。

新主机首次安装会在媒体进程启动前离线生成本机 HTTPS 管理账号和随机口令，关闭通过欢迎页抢先设置账号的窗口。媒体进程按机生成主机证书。
从同机便携实例迁移时，先正常结束它，再从该目录运行安装入口；包旁已有 config 会被保留。
也可显式指定已有配置：

```powershell
.\tools\denbar\service.ps1 -Action Install -ConfigSource 'D:\OldDenbar\config'
```

镜像启用 `require_registered_app = enabled`，在受管应用目录中安装下列两项。实例服务按独占租约选择其中一项，已配对盒子的 `/applist` 只列出这一项。

| 租约 entryType | 入口 | Moonlight 应用 ID | Windows 行为 |
| --- | --- | --- | --- |
| `game` | 云游戏 | `1811640719` | 以游戏用户身份运行 `%ProgramFiles%\denbar-instance\denbar-launcher.exe`，由启动器启动本局游戏。 |
| `desktop` | 云桌面 | `7608024` | 直接串流已登录的 Windows 控制台桌面。入口没有启动命令，也不执行全局准备命令。 |

**本次先交付云桌面。** 全新主机即使尚未安装游戏启动器，也可以接受桌面租约。实例控制服务应显式发送 `"entryType":"desktop"`。申请游戏租约而启动器缺失时，开窗接口返回 HTTP 503 和 `game_launcher_unavailable`。将实际游戏启动器安装到已登记路径后，下一次游戏租约会重新检查，无需重装串流服务。

两个入口均设置 `elevated=false` 和 `allow-client-quit=false`。若独立启动器位于另一受保护目录，用 `-LauncherPath` 指定完整路径，升级会沿用该路径。盒子退出时断开串流，已启动的游戏或桌面入口继续保留，供同局同角色恢复。收局后由实例服务调用本机 `POST /api/apps/close` 关闭入口，游戏局应先完成存档，关闭桌面入口不会注销 Windows 用户。镜像启用 DDX、NVENC 和 LAN/WAN 强制加密，关闭 UPnP，由实例服务管理显示模式。

若旧配置的 `display_device.state` 仍含待恢复的桌面布局，安装会保留该文件并停止。请在主机排空后用原媒体服务完成显示恢复，再由实例服务接管显示模式。

部署公网样机前，先配置按租约放行盒子地址的边界 ACL。主机防火墙只向路由客户端放行媒体程序的 TCP 47984、47989、48010 和 UDP 47998、47999、48000。管理端口 TCP 47990 另有跨网络配置文件的远程阻止规则，本机适配器通过环回地址访问。更改基准端口会同步平移这些端口。

默认程序基目录为 C:/Program Files/DenbarStream，每个版本使用独立目录。
受管记录、机器锁、事务、历史和备份位于 C:/ProgramData/DenbarStream。
安装结果 JSON 给出准确的当前目录及备份路径。不要将开发机的 config 随包复制给全新主机。

### 5070 与 RK3576 的云桌面直连

双机联调使用 5070 的地址 `192.168.2.104` 和盒子的客户端公开证书。一台主机同时保留一个直连桌面授权。授权跨重启保留，直到管理员撤销。云游戏和平台租约仍各自走原入口。

**升级 5070。** 在安装包所在目录打开管理员 PowerShell，使用本次交付的 SHA-256 核验收到的 `denbar-stream.exe`。排空主机，保留原受管部署和配对。以下命令等待安装成功，读取活动版本，并在维护前已手动停服时启动它。

```powershell
$expected = (Read-Host '输入本次发布的安装包 SHA-256').Trim()
if ($expected -notmatch '^[0-9A-Fa-f]{64}$' -or (Get-FileHash -Algorithm SHA256 .\denbar-stream.exe).Hash -ine $expected) { throw '安装包哈希不匹配' }
if (Test-Path "$env:ProgramData\DenbarStream\transaction.json") {
    if ((Start-Process .\denbar-stream.exe -ArgumentList '/Recover' -Wait -PassThru).ExitCode -ne 0) { throw '安装事务恢复失败' }
}
if ((Start-Process .\denbar-stream.exe -ArgumentList '/AllowStop' -Wait -PassThru).ExitCode -ne 0) { throw '升级失败' }
$service = Get-CimInstance Win32_Service -Filter "Name='denbar-stream'"
if ($service.PathName -notmatch '^"(?<wrapper>[^"]+\\tools\\sunshinesvc\.exe)"$') { throw '请核实 SCM 中登记的受管包装器路径' }
$install = Split-Path (Split-Path $Matches.wrapper)
if (![IO.Path]::GetFullPath($install).StartsWith(([Environment]::GetFolderPath('ProgramFiles') + '\'),[StringComparison]::OrdinalIgnoreCase)) { throw '安装根目录不在 Program Files 下' }
$admin = Join-Path $install 'tools\denbar\direct-desktop.ps1'
if (!(Test-Path -LiteralPath $admin -PathType Leaf)) { throw '活动版本缺少直连管理工具' }
if ((Get-Service denbar-stream).Status -ne 'Running') { Start-Service denbar-stream }
Get-CimInstance Win32_Service -Filter "Name='denbar-stream'" | Select-Object Name,StartMode,State
```

**给已配对的盒子授权。** 从正在运行的盒子取得其客户端 X.509 证书 DER 的 SHA-256，通过可信渠道核对指纹。以下命令中的 `$box` 始终指盒子的证书。管理工具通过本机固定证书的 HTTPS 请求完成授权，成功返回 `status=True` 和 `clientUuid`。在同一授权上重复执行会返回相同 UUID。如果早期安装使用运维预置的管理账号且没有凭据交接文件，请给 Grant 或 Revoke 加上 `-Credential (Get-Credential)`。

```powershell
$box = (Read-Host '输入盒子客户端证书 SHA-256（64 位十六进制，无冒号）').Trim()
& $admin -Action Grant -Fingerprint $box
```

**登记全新盒子。** 先由新盒子本地生成客户端身份。通过可信运维渠道取得其公开 PEM 和指纹，新盒子的私钥始终保存在设备内。在 5070 执行下列命令，填入本次新设备的指纹和 PEM 路径。把导出的 `5070-public.pem`、命令输出的主机指纹及媒体地址交给盒子预置。授权数据绑定证书密钥，首连和重连使用双向 TLS，用户在盒子上只需点击“云桌面 → 开始”。首次连接之前，双方的公开身份需要完成上述登记。

```powershell
$box = (Read-Host '输入新盒子的客户端证书 SHA-256').Trim()
& $admin -Action Grant -Fingerprint $box -CertificatePath .\rk3576-client-public.pem
& $admin -Action HostIdentity -HostCertificatePath .\5070-public.pem
```

`HostIdentity` 只导出一个公开证书，并要求输出文件为新文件。已有盒子可以单独运行 `& $admin -Action HostIdentity`，把输出与盒子已保存的主机指纹比对。管理接口只监听受允许的本机访问路径，盒子访问媒体端口。

**两轮验证。** 用改好的盒子客户端从“云桌面”直连，认证 HTTPS `/applist` 的 XML 状态应为 200，唯一应用为“云桌面” `7608024`。先在 2560×1440、60 Hz 设置下确认首帧、键鼠，再断开并重新点击“开始”，确认本次恢复也有首帧且未出现 PIN 提示。换全新的客户端身份重复首连和重连。两轮之间先核对占用并断开旧测试会话，若仍有可恢复的桌面应用，由管理员在本机已认证的 Sunshine 管理界面关闭该应用。撤销旧测试身份后再给新身份授权。

```powershell
& $admin -Action Revoke -Fingerprint $box
```

撤销会断开该客户端的直连串流。对从旧配对提升的证书，撤销后恢复原有配对角色；对本次首次登记的证书，撤销会移除其信任记录。用同一证书再请求桌面应失败。遇 HTTP 404 时，检查安装版本和指纹，全新身份需要公开 PEM。HTTP 409 表示已有授权、待配对、会话、应用或已有受管信任存在冲突，应先核对现场再处理。HTTP 503 表示服务未能持久化变更，应检查主机状态文件、空间和权限，修复后重新执行。回退旧版前先用当前版本撤销直连授权，恢复配置备份后重新核对实际授权状态，快照可能早于授权或撤销操作。

### 本机管理账号交接

受管 ZIP 部署后，`denbar-instance` 从 `%ProgramData%\DenbarStream\deployment.json` 读取活动版本的 `configRoot`，再读取其中的 `denbar-management.json`。原生安装器使用安装目录下的 `config`。交接文件含 HTTPS Basic 使用的 `username` 和 `password`。该文件 ACL 仅允许 SYSTEM、管理员和 `NT SERVICE\denbar-instance` 读取。使用专用服务账号部署时，实例服务安装器须启用该服务 SID。其他主机私钥及备份仅 SYSTEM 和管理员可读。

已有有效管理账号时，安装器沿用其验证数据。若原账号由运维预置且没有交接文件，实例服务需从既有凭据渠道取得口令。已有交接文件和验证数据不一致或不完整时，安装停止，运维先核对同机配置。请在授权维护窗口同步轮换两个组件的凭据。制作母盘时移除运行配置、密钥、配对和管理交接文件，每台新主机独立初始化。

### 本机 HTTPS 证书固定

安装并首次启动媒体服务后，由管理员从受保护的本机配置计算该机器的 TLS 叶证书指纹。受管 ZIP 的命令如下。原生安装器使用已核实的安装根目录加载同一脚本，并传入根目录下的 `config`。

```powershell
$record = Get-Content -Raw -Encoding UTF8 "$env:ProgramData\DenbarStream\deployment.json" | ConvertFrom-Json
. (Join-Path $record.installRoot 'tools\denbar\service-core.ps1')
Get-DenbarHostCertificateFingerprint -ConfigRoot $record.configRoot
```

命令读取 `sunshine.conf` 中的 `cert`，缺省为 `credentials/cacert.pem`，并计算完整 DER 证书的 SHA-256。将输出的 64 位十六进制值随主机标识录入实例服务的受保护信任配置。适配器在发送 HTTPS Basic 凭据前，必须比对服务端实际叶证书的 DER SHA-256。无需导出私钥或开放媒体配置目录。

换证时排空主机，保留受保护的旧证书及密钥，记录旧指纹。停止媒体服务，由管理员安装新证书与匹配密钥，或在维护流程内重新初始化该机身份。重新启动后，从同机受保护文件重新计算指纹，在实例服务更新该主机的固定值，验证旧指纹被拒绝、新指纹可以完成本机管理请求，再恢复调度。回退时同时恢复旧证书、密钥及对应的固定值。

## RK3576 免网页配对

受管实验的起点是 RK3576 盒子 → PC 界面 →「云桌面」→ 点击「开始」。打开页面不分配也不开窗。点击后盒子向 Java 发送 `session.start`，Windows 仅从 Java 接收 `cmd.prepare`。盒子不访问管理接口。实例服务先持久化命令关联，再确认接收，核验当次启动、独占租约、角色、版本、期限、预登记的客户证书摘要和盒子实际来源地址。实验协商、可用范围和回退见随包的 `docs/denbar/instance-handoff.md`。

1. 实例服务固定访问 `https://127.0.0.1:47990`，先核验服务端叶证书 DER SHA-256，再带 Basic 凭据读取 `GET /api/csrf-token`。每次变更在 `X-CSRF-Token` 请求头发送令牌，使用 `Content-Type: application/json`。管理凭据只留本机。
2. 向 `POST /api/denbar/pairing-window` 提交本局参数。桌面请求示意为 `{"sessionId":"01J7N61P4N6S2PF71DHW8QJW3P","address":"192.0.2.20","pin":"<PIN>","ttlSeconds":60,"entryType":"desktop"}`。沿用 Java 的 26 位会话 ULID，使用主机实际看到的盒子来源 IPv4 和保留前导零的四位字符串。桌面必须显式传 `desktop`，独立游戏入口才传 `game`。授权剩余时间向下取整，最多 120 秒，不足一秒拒绝。HTTP 201 且 `waiting` 仅表示开窗。记录截止，向 Java 报 `window_open` 并等确认，再回准备成功。Java 此时才向盒子下发目标。409、响应丢失先查原局，不重开或延长窗口。
3. 使用 `GET /api/denbar/pairing-window?sessionId=<本局编号>` 查询，核对返回的 `entryType`。状态为 `paired` 后把 `clientUuid` 与角色一起记入租约，并用 `GET /api/clients/list` 复核 `named_certs` 只有一条记录，要求 `uuid` 一致、`enabled=true`、`entryType` 和 `certificateSha256` 正确且没有直连授权。全部成立才能向 Java 报 `authorized`。实例重启先核账。404 不能证明已撤权，缺少角色或身份不符时保持停派。
4. 盒子用本局证书请求 `/applist`，仅可启动所列的应用 ID。同局重连使用原证书，只能恢复该角色正在运行的入口。更换角色需要结束原租约、完成撤权和入口清理，再创建新窗口。`DELETE /api/denbar/pairing-window` 仅接收 `{"sessionId":"<本局编号>"}`，用于关闭窗口，已获授权的证书仍需单独撤权。

窗口 `failed`、`expired` 或开窗返回 HTTP 409 时，核对当前租约、运行中的入口、待配对项和客户信任记录。以临时状态参数 `-1` 启动的媒体进程会拒绝受管窗口并返回 HTTP 409。排空主机后，使用可写、持久的本机状态文件正常启动，再恢复调度。

收局先冻结入口、撤销边界 ACL，按原会话关窗并复查配对竞争。向 `POST /api/clients/unpair` 只提交 `{"uuid":"<本局 clientUuid>"}`。若持久化失败，接口返回 HTTP 503 和 `status:false`，本进程已禁用该证书并请求终止其串流，但磁盘可能仍保留旧授权。保持主机排空和边界封禁，修复状态文件的可写性及存储，使用**原 UUID** 重试。收到 `status:true` 后复核列表中 UUID 已消失、原证书不能重连、流与手柄已停止。仅在确认归属、无需保档、无未知残留后关闭原入口。先回报分项清理证据，D1 后保持停派。D2 仅在 Java 要求复检并且全部通过后允许同一测试者再开。回退或恢复到旧备份前同样先排空，恢复后重新对账，防止旧配对再次生效。

旧版手工配对会在屏幕显示 PIN。受管桌面由盒子通过已认证的控制通道关联本局 PIN，待 Java 确认开窗并下发目标后再发起 Moonlight 握手。完成握手还需证明持有相应证书私钥。盒子端交接见随包的 `docs/denbar/rk3576-client-handoff.md`。

## 按需启停和查询

- Start-Denbar.cmd：提权后启动已登记的 SYSTEM 服务，验证实际子进程及端口。
- Stop-Denbar.cmd：先结束客户端串流，再提权停止已登记服务，等待子进程及端口释放。
- Status-Denbar.cmd：只读查询，不提权、不修改服务；普通权限下可能无法读取 SYSTEM 进程映像路径。
- Recover-Denbar.cmd：继续处理安装、回退或卸载中断时留下的事务。

管理员 PowerShell 可使用 `Get-Service denbar-stream` 检查包装器，使用 `Get-Process denbar-stream` 观察媒体进程。开机后还需要可用的控制台游戏会话。
受保护 EXE 的 --shortcut 参数也可用于按需启动，且不会额外开启普通实例。

## 重复安装和升级

包、配置端口及受管镜像设置均匹配时，重复安装只校验已有部署。应用入口、启动器路径或受管配置出现漂移时，安装器会重新生成候选镜像。
不同包用新目录升级，保留旧完整版本及备份；已停止服务在升级后仍保持停止。
升级正在运行的受管服务需显式允许中断：

```powershell
.\Install-Denbar.cmd -AllowStop
```

若修改 sunshine.conf 的 port，重新运行同一安装入口也会准备新目录、保留配置并更新专属防火墙规则。
服务仍运行时同样需要 -AllowStop；Start 不会在端口与受管记录不一致时直接启动。

对于旧版项目包，安装器根据受保护的部署记录、包哈希、包装器路径、服务显示名、账号及启动类型核验 `SunshineService`。排空主机后运行升级，安装器撤销旧版规则并注销旧服务，再注册新版。注册项冲突或存在未受管的上游 Sunshine 服务时，先核对其来源、备份配置并使用原安装包卸载，再通过 `-ConfigSource` 导入同机配置。

### 从未受管的上游安装迁移

1. 在平台排空节点，确认无活动租约、待写存档或待传指令。留存原版已验签的安装包、版本、SHA-256、驱动组合及现有防火墙配置。记录原服务的 `Name`、`StartMode`、`State`、`StartName` 和 `PathName`。从新包的解压根目录启动管理员 PowerShell，运行下列只读核对。核实 `$registration.PathName` 的确指向预期安装根下的 `tools\sunshinesvc.exe`，并核对 `$oldConfig` 是该服务正在使用的目录。非标准路径需要先从实际安装记录确认。

   ```powershell
   . .\tools\denbar\service-core.ps1
   . .\tools\denbar\verify-install.ps1
   $registration = Get-CimInstance Win32_Service -Filter "Name='SunshineService'"
   $registration | Select-Object Name,StartMode,State,StartName,PathName
   $wrapper = Get-DenbarServiceExecutable $registration.PathName
   $oldRoot = Split-Path (Split-Path $wrapper)
   $oldConfig = Join-Path $oldRoot 'config'
   Get-DenbarConfiguration $oldConfig -Preview | Out-Null
   ```

2. 核实来源和版本后停止原服务，确认包装器及其媒体进程退出。将完整配置备份到安装目录外的本机受保护目录，并另生成用于导入的副本。下面的命令使用两个独立目录，原始备份保留原有绝对路径，导入副本将配置目录内的绝对引用转换为相对路径。输入配置含目录外的引用时，预检会指出需要归拢的文件。保留 `$vault` 路径和原安装包位置。

   ```powershell
   Stop-Service -Name $registration.Name -ErrorAction Stop
   (Get-Service -Name $registration.Name).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(35))
   $vault = Join-Path $env:ProgramData ('DenbarMigration-' + [guid]::NewGuid().ToString('N'))
   New-Item -ItemType Directory -Path $vault -ErrorAction Stop | Out-Null
   Set-DenbarWindowsProtection $vault $true
   $permissions = @{ Protect = { param($p,$private) Set-DenbarWindowsProtection $p $private } }
   $old = Get-DenbarConfiguration $oldConfig
   Copy-DenbarConfiguration $old (Join-Path $vault 'original\config') $permissions $false $false
   Copy-DenbarConfiguration $old (Join-Path $vault 'import\config') $permissions $false $true
   Assert-DenbarFiles $old.files (Join-Path $vault 'original\config')
   $evidence = @{ files=$old.files; service=($registration | Select-Object Name,StartMode,State,StartName,PathName) }
   Write-DenbarJson $evidence (Join-Path $vault 'migration.json') $permissions
   ```

3. 使用 Windows“已安装的应用”中对应版本的 Sunshine 原卸载入口。核对 `Get-Service SunshineService,sunshinesvc -ErrorAction SilentlyContinue` 没有遗留注册，并检查原程序路径的防火墙规则已清理。执行 `.\Install-Denbar.cmd -ConfigSource (Join-Path $vault 'import\config')`。核对新服务、媒体父子 PID、管理证书固定值、媒体连通及旧配对处置结果。分别以游戏局和桌面局验收各自唯一可见的应用 ID，完成一局的清理后再测试下一局。验收前保持排空。

4. 若验收失败，完成在途 Denbar 安装事务的恢复，再运行 `.\Uninstall-Denbar.cmd -AllowStop` 撤回已注册的候选服务。用已留存的原版包安装到原路径，停止原服务。将本次重装生成的配置另存到受保护的维护目录，再将 `original\config` 的完整副本放回原配置路径并核对备份清单。按已记录的启动方式、运行状态、旧版防火墙规则和证书固定值恢复服务。若验收期间产生了新配对，先与实例服务核对并处置这些变化，再恢复调度。

成功升级后，使用 `Rollback-Denbar.cmd` 恢复上一次确认的包。回退会恢复对应版本的服务名、显示名、媒体文件、配置及启动类型，并保留最新配对和凭据。若当前服务在运行，排空后使用 `Rollback-Denbar.cmd -AllowStop`。首次安装没有上一个版本可供回退。

使用 `Uninstall-Denbar.cmd` 注销受管服务并移除该包的防火墙规则。排空并准备停止运行中服务时传入 `-AllowStop`。卸载保留版本目录、主机配置、密钥、备份及部署记录，以便同机重新安装。若卸载中断，用 `Recover-Denbar.cmd` 继续。

## 已删除旧服务后重新安装

正常升级可以直接运行新版 Install-Denbar.cmd。若已手工删除旧 SunshineService，安装器会检测残留的受管记录。
旧 config 仍在时，双击安装入口即可导入并备份它。新服务启动验证成功后，安装器用新记录替换活动 deployment.json，
将旧记录放入 ProgramData/DenbarStream/history 下本次事务的 staleDeployment 字段。结果中的 archivedRecord 给出该文件路径。
Status-Denbar.cmd 输出 staleDeployment 为 true 时，表示旧记录仍在但服务已经缺失。

旧 config 已移走或删除时，从同机保留的完整配置中确认要导入的目录，再在新版解压目录运行下面的命令。

```powershell
.\Install-Denbar.cmd -ConfigSource 'D:\RetainedDenbar\config'
```

首次安装的备份可能早于配对，因此需要手工选择包含原状态文件、证书和私钥的完整来源。旧版本目录、配置和备份保留。
有待恢复事务时先用 Recover-Denbar.cmd。重新安装失败时会撤回候选服务，原受管记录与候选配置保留。
若新服务已确认、只剩归档未完成，Recover-Denbar.cmd 会补做归档。

## 配置路径与失败恢复

指向原 config 内部文件的绝对路径会转为相对路径，备份保留原始字节。
引用 config 外部的证书、状态、凭据、应用或日志路径，以及 UNC、重解析点、加密或缺失文件，会在停止旧服务前拒绝。
应先把需要的文件归拢到同机 config 并更新引用，再执行安装。不要通过删除锁或事务文件规避检查。

失败后保留所有版本和配置备份，恢复原服务路径及原运行状态。
中断后存在 transaction.json 时，先运行 Recover-Denbar.cmd，不手工删除日志。
候选版本已经接受新配对时，回退保留最新兼容配置，并另备份旧配置；不以旧哈希覆盖新配对。
回退失败返回非零，保留证据，不宣告成功。

## 实机验证

安装成功只证明服务身份、会话、权限和监听检查通过。请再用真实 Moonlight/RK3576 验证图像、音频、输入和 UAC。
Nvidia profile 的 encoder 应为 nvenc，adapterName 来自目标主机 tools/dxgi-info.exe。
发布前应验证实际 NVENC、选定输出、目标帧率和盒子呈现。安装器为样机生成候选档位，硬件验收记录决定可调度能力。
字段和实际 actualEncoder/hardware 的区别见 [Windows 开发与部署指南](windows-vscode-deployment.md)。

自动化可调用 PowerShell 入口；WhatIf 为只读计划，NoElevation 在缺少管理员权限时直接失败。
CMD 默认保留窗口便于阅读结果；环境变量 DENBAR_NO_PAUSE=1 可关闭末尾暂停，退出码原样传递。
