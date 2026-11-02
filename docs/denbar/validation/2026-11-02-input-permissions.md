# Windows 管理员窗口和 UAC 输入权限排查

## 范围和结论

2026-11-02 首先对本机正在运行的便携 Sunshine 进行只读排查。用户报告普通桌面键鼠可用，
打开 UAC 提示或管理员 PowerShell 后，RK3576 无法正常控制。
客户端提供的关联 runId 为 `41BFED2FD378AD92ECF25FCC96D5689F`；首次只读排查没有重新 launch/resume，
也没有将本机令牌采样冒充成运行程序已有的 diagnostics 字段。

首次采样已实测便携 Sunshine 权限不足。管理员窗口的输入完整性限制与 UAC 安全桌面的访问限制需要分别验证，
本轮不修改客户端、输入协议或系统 UAC 设置。

## 实测证据

- 程序：当前开发 ZIP 解压目录内的 `sunshine.exe`，目录版本标识为 `8e0f9b4b`。
- PID `25220`，Session ID `2`；命令行仅含可执行文件，没有自定义配置参数。
- 2026-11-02 16:06:21 +08:00 读取实际进程令牌：普通登录用户、Medium 完整性等级，
  RID `8192`，`TokenIsElevated=false`、`TokenElevationType=Limited`、`TokenUIAccess=false`。
- 未发现 Sunshine/Denbar Windows 服务；“双击运行”当前是用户进程，并非 SCM 管理的服务。
- 14:53—14:55 的现有日志反复记录 `submit Windows mouse input` 拒绝访问、
  `Failed to Open Input Desktop [0x00000005]` 和 `DuplicateOutput() test failed [0x80070005]`。
  本次采样时可访问的输入桌面是 `Default`，没有主动触发 UAC 或注入测试按键。
- 当前包内 `sunshine.exe` SHA-256：
  `d01985cc4e07febf238e730e41e47b9d09c51dc34151c69d49688a35b6d02117`。
- 当前服务启动器 SHA-256：
  `e9772775df452e1aca7fa34bb33a946dd619bcaa07fddc5a7cf9a239e2f662da`。

当前版本的失败输入路径是 `virtualhid_input.cpp` 调用锁定的 libvirtualhid Windows 后端，
其 SendInput 路径在失败时尝试同步输入桌面并重试，但不会提升进程权限。
日志中的 `initialized windows-umdf backend` 不能单独证明键鼠使用了驱动 HID 路径。
本轮失败日志明确来自 `submit Windows mouse input` 路径。

Microsoft 的 [SendInput 文档](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-sendinput)
说明输入注入受 UIPI 约束，只能作用于同等或更低完整性等级的进程；返回值和 GetLastError 不能单独识别 UIPI。
[DuplicateOutput 文档](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgioutput1-duplicateoutput)
将安全桌面捕获列为需要 LOCAL_SYSTEM 的场景。因此，仅把 Sunshine 作为普通管理员运行，
不能承诺同时解决 UAC 安全桌面的画面和输入。

## 服务切换方案

复用当前包内的 `tools/sunshinesvc.exe`。它复制服务进程的 LocalSystem 令牌，
将子进程放入活动控制台会话的 `winsta0\default`，然后启动同包 `sunshine.exe`。
不能用直接在 Session 0 启动捕获进程代替该启动器。

当前开发包及配置继承了 Authenticated Users 的修改权限，不能直接用该可写目录承载 LocalSystem 服务。
用户批准断流及新增服务后，采用以下固定方案：

1. 将完整包部署到 `C:/Program Files/DenbarStream/8e0f9b4b`，校验二进制、DLL、资源及目录权限；
   普通用户不能替换服务加载的程序、脚本或配置，私钥和凭据仅允许可信管理主体访问。
2. 正常结束当前串流和旧进程，备份并复制完整 `config`，保留账号、证书、私钥、配对、应用、profile
   及事务文件。当前空 `sunshine.conf` 是有效配置，不能因此丢弃其余文件。
3. 再次确认没有同名或旧版服务，仅新增 `SunshineService`，使用精确的受保护启动器路径、
   LocalSystem 账号和按需启动；不自动设置开机启动。
4. 按新程序路径添加必要且有独立名称的防火墙规则，保留原规则。
   不直接运行会停止、重配服务或批量删除同名规则的安装/卸载脚本。
5. 核验实际 Sunshine 子进程的 System 令牌、活动会话、管理接口和端口归属，再由 RK3576 重新连接。

回退时，只停止并移除本次新建的服务及规则，保留新目录和失败证据，再启动原便携目录。
原目录的配置和配对数据不覆盖、不删除。

## 用户以管理员启动后的对照

用户随后自行退出旧实例，并以管理员身份重新启动 Sunshine，反馈管理员 PowerShell 内的键鼠已正常，
但 UAC 提示仍不可见、不可点击。该管理员窗口结果来自用户实测，不是代理自动注入按键的结果。

2026-11-02 16:55:14 +08:00 读取新 PID `19136` 的实际令牌，确认 High 完整性等级，
RID `12288`、`TokenIsElevated=true`、`TokenElevationType=Full`、`TokenUIAccess=false`，Session ID 仍为 2。
服务清单仍为空。当前采样进程为 Medium，CIM 未提供该提升进程的路径和命令行，因此不以空字段推断进程不存在。

同一包日志在 16:54 的新记录继续出现 `OpenInputDesktop [0x00000005]`、
`DuplicateOutput() test failed [0x80070005]` 及 Windows 鼠标注入拒绝访问。
该对照进一步区分了 High 管理员窗口和 UAC 安全桌面的权限要求，该时点尚未切换 SYSTEM 服务。
后续从原目录日志确认 High 对照会话 runId 为 `7C9ADE340965F4D4E7CFEAA826AC64B1`，不能用首次排查的旧 runId 标识这次对照。

## 后续验证范围

服务切换后分别测试普通窗口、管理员 PowerShell、任务管理器、UAC 画面与输入、关闭 UAC 后恢复。
其中本次已完成的用户实测结果见文末；任务管理器单项尚未单独确认。
新 launch/resume 使用新的 runId；客户端记录每项结果及 generation，不能沿用旧 runId 代表新会话。
真实游戏、Raw Input/反作弊兼容性仍需逐项实测，管理员 PowerShell 正常不等于所有游戏通过。

首次只读检查未安装服务、修改 ACL/防火墙或停止进程；6 个配置及凭据文件的哈希清单、令牌 JSON
和只读采样脚本仅保存在 Git 忽略的本地执行目录。High 管理员启动由用户自行执行；后续批准的服务切换见下文。

## 已批准切换后的执行预检

用户已明确批准中断当前 RK3576 串流、备份并保留配置/证书/配对、切换为按需 SYSTEM 服务及 UAC 实测。
本轮准备的脚本固定目标版本和目录；固定 ZIP SHA-256 为
`9abc6680e8c1bfcd624fd436b0257689de6870d09116669badec553acb2e1dc0`，148 个包文件与原 ZIP 逐项一致。
预检确认目标目录、服务名及两个新规则名尚未占用；源目录没有重解析点。
ACL 写权限掩码的 9 个用例通过，官方终止助手以 DETACHED_PROCESS 启动后，在专用测试进程中收到 CTRL-C 并正常退出。
独立只读审查核对了受保护父目录、配置先保护后复制、固定包校验、依赖暂存和失败恢复的守卫。

管理员脚本及依赖已复制到当前操作者专有的 AppData/Local 暂存目录并核对哈希。
首次 RunAs 请求由 Windows 返回“操作已被用户取消”，该次未执行脚本。
用户随后确认提权时，脚本先因 Windows PowerShell 5.1 的无 BOM 中文编码解析问题退出，尚未改动服务；
已用 SID 检查替代本地化名称匹配，在 Windows PowerShell 5.1 重新执行预检通过后再次运行。

## 18:30 服务切换与主机验证

2026-11-02 18:30:10 正常退出原 PID 19136，18:30:19 完成服务启动及后置检查：

- 完整包位于 `C:/Program Files/DenbarStream/8e0f9b4b`，148 个包文件与固定 ZIP 一致，程序哈希未改变。
- 完整配置备份位于 `C:/ProgramData/DenbarStream/Backups/switch-20261102-183002/config`。
  原便携目录及配置保留；新配置、备份的账号、证书、私钥、配对、应用与 profile 的 6 个文件哈希一致。
- `SunshineService` 账号为 LocalSystem，启动方式为 Manual，服务 PID 24808。
  实际 Sunshine 子 PID 21352 为 `NT AUTHORITY\SYSTEM`、System 完整性等级（RID 16384）、活动 Session 2。
- TCP 47984、47989、47990、48010 均由 PID 21352 监听。匿名管理 GET 返回 401，认证要求保持生效。
- 新建两条独立命名的程序防火墙规则，限定新 EXE、Private 和 LocalSubnet；原规则保留。
- 独立复核目标树 176 个文件/目录的所有者及写权限通过，普通用户不能修改服务加载的文件；
  新配置及备份根目录无 Everyone、Authenticated Users、Users 的广泛读取授权。
- 桌面已创建 `Denbar SYSTEM Service.lnk`，目标为新 EXE，参数为 `--shortcut`。
  服务运行时再次调用该入口，不会产生第二个串流服务端进程，实际子 PID 保持不变。

18:32:37 生成新的 SYSTEM 会话 runId `4D8F9BD5184A1682F32B49DD7F9E6564`，18:32:40 记录 CLIENT CONNECTED。
日志记录 HEVC QSV、请求 60 fps、编码比特率 14988000 bit/s、音频 F32/48 kHz/双声道及 Opus 初始化。
这些日志不替代客户端的 UAC 画面、键鼠和关闭后恢复实测，不能仅由服务 Running、端口或编码器成功推断通过。

## RK3576 用户实测结果

用户在本次 SYSTEM 会话 `4D8F9BD5184A1682F32B49DD7F9E6564` 中明确反馈：

- 客户端重新连接成功，普通桌面及管理员 PowerShell 的画面、键鼠正常。
- UAC 提示画面可见。
- UAC 内键盘 Tab/方向键导航及鼠标操作正常，可点“否”关闭。
- 再次触发后可用 Esc 关闭。
- 关闭 UAC 后，原桌面的键入和拖动恢复正常。

以上是 RK3576 操作者按指定步骤完成的人工联调结果；主机侧 SYSTEM 令牌、会话、端口、配置哈希
及同 runId 日志作为关联证据，不将用户观察冒充自动化测量。后续主机日志未记录本次会话的
OpenInputDesktop/鼠标/键盘访问拒绝或 DuplicateOutput 权限错误。
本次 UAC 显示、键鼠、关闭恢复项通过；实际游戏、Raw Input/反作弊和 1440p240 仍按原待测范围处理。

联调连接后，`sunshine_state.json` 于 18:32:37 写入一个新增客户端记录，不能再要求其整文件哈希等于部署前备份。
已逐项确认原配对记录的名称、证书、UUID、启用状态全部保留，账号、密码摘要、salt、主机 uniqueid 不变；
其余 5 个配置/证书文件的哈希继续一致。新增配对状态保留，不用部署前备份将其回滚。
若日后回退到旧目录，应先备份当前最新完整配置，再保留这次新增的配对进展。

日常启动、查询与停止方法见 [SYSTEM 服务按需操作](../windows-vscode-deployment.md)。
本轮没有修改原生源码或客户端协议，也没有授予任何 1440p240 模式验收资格。
