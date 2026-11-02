# Windows ZIP 一键 SYSTEM 服务设计

将已经实测通过的“受保护完整包、完整配置备份、Sunshine 启动器、Manual/LocalSystem 服务”固化为随 ZIP 发布的工具。
沿用已有技术和用户已选择的流程，由主代理直接实施；不重选服务架构，不修改采集、编码、Moonlight 或输入协议。

## 入口和使用

ZIP 根目录提供 Install-Denbar.cmd、Start-Denbar.cmd、Stop-Denbar.cmd、Status-Denbar.cmd 和 Recover-Denbar.cmd。
统一调用 tools/denbar/service.ps1 的 Install/Start/Stop/Status/Recover 动作。写操作自动请求 UAC；Status 和 -WhatIf 只读。
Windows PowerShell 5.1 为最低宿主，兼容 PowerShell 7，脚本使用 ASCII；用户说明使用中文。
默认安装到 Program Files/DenbarStream 的独立版本目录，服务名固定为 SunshineService，账号 LocalSystem，启动方式 Manual。
首次安装启动一次并验证；以后可以使用脚本或受保护 EXE 的 --shortcut 按需启动。

## 配置和归属

包内文件清单在 CPack 安装阶段生成，包含构建指纹及所有发行文件 SHA-256，排除清单自身和私有运行配置。
复制前后验证清单；清单不替代下载 ZIP 的外部哈希或来源信任。
机器级受保护 ledger 记录本工具管理的服务、版本、规则和备份。未知同名服务、legacy 服务、前台实例或无归属端口在变更前拒绝。
当前本机手动部署的服务没有新工具 ledger，不自动接管，也不用新脚本升级它。
新安装可导入同机包旁 config 或显式 -ConfigSource；升级始终采用旧管理实例的完整 config。
保留隐藏文件、空配置、证书、私钥、管理员凭据、配对、apps、profile 和事务元数据，不随 ZIP 分发开发机私有配置。
配置内数据路径若位于原 config 内则改为相对路径；任意外部文件引用、逃逸路径或重解析点在停服务前拒绝，要求操作者先归拢。
不自动设置或覆盖 Nvidia profile、不安装驱动、不授予 1440p240 资格；目标 RTX 驱动、显示和 NVENC 仍需实机验证。

## 事务和权限

Program Files 下程序树仅 SYSTEM/Administrators 可写；配置、备份及 ledger 限可信操作者和管理主体，验证父目录不可替换。
机器锁防止并发。保留旧版本，升级运行中的已管理服务必须传 -AllowStop；默认阻止中断串流。
先验证/准备新包，再停止已管理实例、备份完整配置、切换、验证实际 System 令牌/活动会话/端口，最后提交 ledger。
持久化 journal 支持失败回退；中断事务用 Recover 恢复旧服务路径和原运行状态，不删除唯一配置或失败证据。
回退本身失败时报告具体当前状态，不宣告成功、不继续覆盖或清理。
防火墙规则使用独立名称，限定目标程序、Private、LocalSubnet 和实际端口，保留无关规则。

## 验证

自包含 PowerShell 测试以临时文件执行真实清单、复制、备份、路径和事务检查；通过注入服务操作测试状态转换及故障回退。
在 Windows PowerShell 5.1 和 PowerShell 7 各运行一次，覆盖空格/中文/特殊字符、UAC 参数传递、错误退出码及只读入口。
构建 ZIP 后逐文件验证新增入口、脚本、清单和说明，确认无运行配置。当前服务、RK3576 串流不作为安装测试目标。

## 方案依据

直接复用现有 PowerShell 和启动器，目标机器无需 Python、Node、MSYS2 或 IDE。
保留已有 NSIS/旧服务脚本作为上游工具；新入口不调用其停止同名服务、删除 legacy 服务或重置用户目录的行为。
不新增 MSI/自定义原生服务，因为现有启动器已通过本机 UAC 联调，新增架构不改善本任务的部署目标。
