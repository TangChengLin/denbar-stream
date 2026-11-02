# Windows 管理员窗口和 UAC 输入权限排查

## 范围和结论

2026-11-02 对本机正在运行的便携 Sunshine 进行只读排查。用户报告普通桌面键鼠可用，
打开 UAC 提示或管理员 PowerShell 后，RK3576 无法正常控制。
客户端提供的关联 runId 为 `41BFED2FD378AD92ECF25FCC96D5689F`；首次只读排查没有重新 launch/resume，
也没有将本机令牌采样冒充成运行程序已有的 diagnostics 字段。

已实测当前 Sunshine 权限不足。管理员窗口的输入完整性限制与 UAC 安全桌面的访问限制需要分别验证，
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

## 待批准的服务切换

复用当前包内的 `tools/sunshinesvc.exe`。它复制服务进程的 LocalSystem 令牌，
将子进程放入活动控制台会话的 `winsta0\default`，然后启动同包 `sunshine.exe`。
不能用直接在 Session 0 启动捕获进程代替该启动器。

当前开发包及配置继承了 Authenticated Users 的修改权限，不能直接用该可写目录承载 LocalSystem 服务。
拟采用以下固定方案，执行前需批准断流及新增服务：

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
该对照进一步区分了 High 管理员窗口和 UAC 安全桌面的权限要求，SYSTEM 服务方案仍待批准和实测。
用户重启后的会话 runId 尚待补齐，不能用首次排查的旧 runId 标识这次对照。

## 尚待验证

服务切换后分别测试普通窗口、管理员 PowerShell、任务管理器、UAC 画面与输入、关闭 UAC 后恢复。
新 launch/resume 使用新的 runId；客户端记录每项结果及 generation，不能沿用旧 runId 代表新会话。
真实游戏、Raw Input/反作弊兼容性仍需逐项实测，管理员 PowerShell 正常不等于所有游戏通过。

代理的只读检查未安装服务、修改 ACL/防火墙或停止进程；6 个配置及凭据文件的哈希清单、令牌 JSON
和只读采样脚本仅保存在 Git 忽略的本地执行目录。管理员启动由用户自行执行，代理未切换服务。

## 已批准切换后的执行预检

用户已明确批准中断当前 RK3576 串流、备份并保留配置/证书/配对、切换为按需 SYSTEM 服务及 UAC 实测。
本轮准备的脚本固定目标版本和目录；固定 ZIP SHA-256 为
`9abc6680e8c1bfcd624fd436b0257689de6870d09116669badec553acb2e1dc0`，148 个包文件与原 ZIP 逐项一致。
预检确认目标目录、服务名及两个新规则名尚未占用；源目录没有重解析点。
ACL 写权限掩码的 9 个用例通过，官方终止助手以 DETACHED_PROCESS 启动后，在专用测试进程中收到 CTRL-C 并正常退出。
独立只读审查核对了受保护父目录、配置先保护后复制、固定包校验、依赖暂存和失败恢复的守卫。

管理员脚本及依赖已复制到当前操作者专有的 AppData/Local 暂存目录并核对哈希。
首次 RunAs 请求由 Windows 返回“操作已被用户取消”，管理员脚本没有启动；目标目录未创建，
PID 19136 仍在运行，未安装服务或修改防火墙。正在等待本机完成系统提权，或由操作者在既有管理员 PowerShell 执行该脚本。
因此，服务身份/启动停止/UAC/恢复等后置验证均保持待测，没有记录为通过。
