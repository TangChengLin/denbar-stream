# Windows ZIP 一键 SYSTEM 服务

完整解压新 ZIP 到普通工作目录。目标 RTX 30/50 主机需要 Windows、适配显卡的 Nvidia 驱动和有效桌面，
不需要 IDE、MSYS2、Python 或 Node。工具使用 Windows 自带 PowerShell 5.1，也支持 PowerShell 7。
请先验证 ZIP 外部 SHA-256 和来源；包内 denbar-package.json 用于逐文件校验，不是数字签名。

## 首次安装

双击 ZIP 根目录的 Install-Denbar.cmd，在目标机器确认 Windows UAC。脚本会：

1. 校验完整发行文件，检查同名服务、前台实例、端口和目录权限。
2. 将完整包复制到 Program Files 下的独立版本目录，并保护文件权限。
3. 备份同机完整配置，在受保护的候选配置目录生成服务镜像。私钥、凭据、已有配对和备份仅供 SYSTEM 与管理员读取。
4. 将 `tools/sunshinesvc.exe` 注册为 `denbar-stream`，显示名为 `denbar-stream`，使用 LocalSystem 账号，随 Windows 自动启动。
5. 由包装器在活动控制台启动 `denbar-stream.exe`，校验实际媒体 PID、父 PID、SYSTEM 令牌、控制台会话和监听端口，再提交受管部署记录。

新主机首次安装会在媒体进程启动前离线生成本机 HTTPS 管理账号和随机口令，关闭通过欢迎页抢先设置账号的窗口。媒体进程按机生成主机证书。
从同机便携实例迁移时，先正常结束它，再从该目录运行安装入口；包旁已有 config 会被保留。
也可显式指定已有配置：

```powershell
.\tools\denbar\service.ps1 -Action Install -ConfigSource 'D:\OldDenbar\config'
```

唯一的“云游戏”入口调用 `%ProgramFiles%\denbar-instance\denbar-launcher.exe`，并显式设置 `elevated=false`。若独立的启动器包安装在另一受保护目录，使用 `-LauncherPath` 指定完整路径。升级会沿用上次登记的路径。镜像启用 DDX、NVENC 和 LAN/WAN 强制加密，关闭 UPnP，由实例服务管理显示模式。

镜像使用 `require_registered_app = enabled`，盒子须通过应用列表里的“云游戏”编号发起会话。该入口设置 `allow-client-quit=false`，盒子退出和管理端批量撤权都会断开媒体连接并保留启动器与游戏。实例服务确认存档安全后，通过本机 `POST /api/apps/close` 结束应用。

若旧配置的 `display_device.state` 仍含待恢复的桌面布局，安装会保留该文件并停止。请在主机排空后用原媒体服务完成显示恢复，再由实例服务接管显示模式。

部署公网样机前，先配置按租约放行盒子地址的边界 ACL。主机防火墙只向路由客户端放行媒体程序的 TCP 47984、47989、48010 和 UDP 47998、47999、48000。管理端口 TCP 47990 另有跨网络配置文件的远程阻止规则，本机适配器通过环回地址访问。更改基准端口会同步平移这些端口。

默认程序基目录为 C:/Program Files/DenbarStream，每个版本使用独立目录。
受管记录、机器锁、事务、历史和备份位于 C:/ProgramData/DenbarStream。
安装结果 JSON 给出准确的当前目录及备份路径。不要将开发机的 config 随包复制给全新主机。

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

3. 使用 Windows“已安装的应用”中对应版本的 Sunshine 原卸载入口。核对 `Get-Service SunshineService,sunshinesvc -ErrorAction SilentlyContinue` 没有遗留注册，并检查原程序路径的防火墙规则已清理。执行 `.\Install-Denbar.cmd -ConfigSource (Join-Path $vault 'import\config')`。核对新服务、媒体父子 PID、唯一应用编号、管理证书固定值、媒体连通及旧配对处置结果，验收前保持排空。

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
