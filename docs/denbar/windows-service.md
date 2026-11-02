# Windows ZIP 一键 SYSTEM 服务

完整解压新 ZIP 到普通工作目录。目标 RTX 30/50 主机需要 Windows、适配显卡的 Nvidia 驱动和有效桌面，
不需要 IDE、MSYS2、Python 或 Node。工具使用 Windows 自带 PowerShell 5.1，也支持 PowerShell 7。
请先验证 ZIP 外部 SHA-256 和来源；包内 denbar-package.json 用于逐文件校验，不是数字签名。

## 首次安装

双击 ZIP 根目录的 Install-Denbar.cmd，在目标机器确认 Windows UAC。脚本会：

1. 校验完整发行文件，检查同名服务、前台实例、端口和目录权限。
2. 将完整包复制到 Program Files 下的独立版本目录，并保护文件权限。
3. 先保护配置目录，再导入和备份完整配置；保留隐藏文件、空配置、证书、私钥、账号、配对、应用、profile 和事务元数据。
4. 注册 SunshineService，账号 LocalSystem，启动方式 Manual，并创建限定 Private/LocalSubnet 的程序端口规则。
5. 首次安装启动一次，验证实际 SYSTEM 子进程、活动用户会话和管理/串流端口，最后提交受管部署记录。

安装包不含开发机的配置和私钥。新主机由 Sunshine 生成自己的配置、证书及首次账号设置入口。
从同机便携实例迁移时，先正常结束它，再从该目录运行安装入口；包旁已有 config 会被保留。
也可显式指定已有配置：

```powershell
.\tools\denbar\service.ps1 -Action Install -ConfigSource 'D:\OldDenbar\config'
```

默认程序基目录为 C:/Program Files/DenbarStream，每个版本使用独立目录。
受管记录、机器锁、事务、历史和备份位于 C:/ProgramData/DenbarStream。
安装结果 JSON 给出准确的当前目录及备份路径。不要将开发机的 config 随包复制给全新主机。

## 按需启停和查询

- Start-Denbar.cmd：提权后启动已登记的 SYSTEM 服务，验证实际子进程及端口。
- Stop-Denbar.cmd：先结束客户端串流，再提权停止已登记服务，等待子进程及端口释放。
- Status-Denbar.cmd：只读查询，不提权、不修改服务；普通权限下可能无法读取 SYSTEM 进程映像路径。
- Recover-Denbar.cmd：处理中断事务，恢复原服务路径和原运行/停止状态。

Manual 表示不会随开机启动；关闭浏览器或安装窗口不会停止服务。
管理员 PowerShell 也可使用 Start-Service、Get-Service、Stop-Service，服务名为 SunshineService。
受保护 EXE 的 --shortcut 参数也可用于按需启动，且不会额外开启普通实例。

## 重复安装和升级

相同包且配置端口未改变时，重复安装只校验已有部署，不覆盖配置，也不停止服务。
不同包用新目录升级，保留旧完整版本及备份；已停止服务在升级后仍保持停止。
升级正在运行的受管服务需显式允许中断：

```powershell
.\Install-Denbar.cmd -AllowStop
```

若修改 sunshine.conf 的 port，重新运行同一安装入口也会准备新目录、保留配置并更新专属防火墙规则。
服务仍运行时同样需要 -AllowStop；Start 不会在端口与受管记录不一致时直接启动。

工具只升级自己登记的服务。第三方 Sunshine、legacy 服务和未登记的手工服务不会被自动接管。
请先保留其完整配置，另行核对处理旧服务，再使用 ConfigSource 导入。
本机此前手工登记的 8e0f9b4b 服务不会被开发测试自动替换。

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
工具不自动覆盖已有 profile，不安装显卡/HID 驱动，不授予 2560x1440@240 资格。
字段和实际 actualEncoder/hardware 的区别见 [Windows 开发与部署指南](windows-vscode-deployment.md)。

自动化可调用 PowerShell 入口；WhatIf 为只读计划，NoElevation 在缺少管理员权限时直接失败。
CMD 默认保留窗口便于阅读结果；环境变量 DENBAR_NO_PAUSE=1 可关闭末尾暂停，退出码原样传递。
