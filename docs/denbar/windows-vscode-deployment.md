# Windows 开发、VS Code 快捷操作与 Nvidia 主机部署

本工程当前目录为 `E:/VisualStudioCodeProjects/denbar-stream`。保留并使用固定的 `C:/msys64` UCRT64 工具链。
编译器为 GCC 16.2.0，语言标准 C++23；CMake 4.4.4、Ninja 1.13.2、静态 Qt 6.12.0 和 FFmpeg 依赖沿用锁文件。
本文中的 RTX 30/50 配置是待实机验证的候选，不能当作已经完成的性能验收。

## VS Code 终端与 PATH

用 VS Code 的“文件 → 打开文件夹”打开上述新目录。安装工作区推荐的 C/C++ 和 CMake Tools 扩展。
工作区配置已指定 GCC、C++23 和 Release 构建生成的 `compile_commands.json`，并关闭 CMake Tools 的自动配置，避免使用未配置好的默认 MSVC 环境。
正式构建入口为以下 Tasks；它们统一通过 `C:/msys64/msys2_shell.cmd` 进入 UCRT64。

用户 PATH 已包含 `C:/msys64/ucrt64/bin`。但已经启动的 VS Code、已有集成终端会继承旧环境，
持久终端也可能恢复旧会话。工作区的 `terminal.integrated.env.windows` 为新建终端显式前置该目录。
关闭原集成终端，再新建 PowerShell，执行：

```powershell
Get-Command gcc, g++, cmake, cpack, ninja
where.exe gcc
gcc --version
```

首个 gcc 路径应为 `C:\msys64\ucrt64\bin\gcc.exe`。已有终端可临时刷新：

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
gcc --version
```

若编辑器整体仍继承旧 PATH，保存工作后完全退出所有 VS Code 进程，再重新打开新目录。
终端下拉菜单也提供 `MSYS2 UCRT64`，其环境与普通 PowerShell 不同；即使普通 PowerShell 能找到 gcc，
工程构建仍应通过仓库的 UCRT64 包装命令执行。
参考：[VS Code 终端环境继承](https://code.visualstudio.com/docs/terminal/advanced)、[MSYS2 环境](https://www.msys2.org/docs/environments/)。

## 不离开编辑器的快捷操作

按 `Ctrl+Shift+B` 执行默认任务 `Denbar: Build Release`。
按 `Ctrl+Shift+P`，选择 `Tasks: Run Task`（运行任务），可运行：

- `Denbar: Check environment`：列出实际工具路径与版本。
- `Denbar: Configure Release`：配置 Release；检测源码目录已移动时刷新不再可复用的 CMake 缓存。
- `Denbar: Build Release`：配置并编译，不安装服务。
- `Denbar: Native tests`：配置测试构建、编译 `test_sunshine` 并运行完整原生测试。
- `Denbar: Web tests`：运行 Web 测试。
- `Denbar: Build docs`：同步锁定的文档依赖，准备现有主题资源并构建 Doxygen/Dockle。
- `Denbar: Package Release ZIP`：编译 Release、生成完整 ZIP 与 SHA-256 文件。
- `Denbar: Deploy package locally`：校验 ZIP 的所有文件，原子解压到本机独立目录，不启动进程。
- `Denbar: Deploy and run isolated`：打包、解压到以包哈希区分的本机目录，并启动独立进程。
  本次迁移将原有配对、profile 和凭据复制到稳定的 `local-runtime` 目录；任务沿用该配置，已有 Sunshine 或所需端口被占用时会拒绝重复启动。

任务使用 `tools/denbar/develop.ps1` 和 `develop.sh`，从脚本位置计算仓库根，不依赖固定的源码盘符。
脚本会优先使用当前 PowerShell 自带的模块，避免 VS Code 从 PowerShell 7 继承的模块路径使 Windows PowerShell 5.1
在 ZIP 生成后找不到 `Get-FileHash`，并保留原有模块搜索路径。
也可以从 PowerShell 调用，例如：

```powershell
.\tools\denbar\develop.ps1 -Action Build -Variant Release
.\tools\denbar\develop.ps1 -Action Package
```

Release 编译目录为 cmake-build-denbar-release，测试目录为 cmake-build-denbar。
打包输出示例（COMMIT8 表示实际提交号前八位）：

```text
cmake-build-denbar-release/dist/denbar-stream-COMMIT8-win64-dev.zip
cmake-build-denbar-release/dist/denbar-stream-COMMIT8-win64-dev.zip.sha256
cmake-build-denbar-release/dist/denbar-stream-COMMIT8-win64-dev.zip.manifest.json
cmake-build-denbar-release/dist/latest-package.txt
```

manifest 记录实际编译进程序的源码、脏状态和依赖指纹，以及包哈希；latest-package.txt 记录最新包名。
本机部署在 local-deploy 子目录，完整包之间不混用 DLL、Web 资源或着色器。
单独调用 Run 而未传 `-ConfigPath` 时，创建并使用 `cmake-build-denbar-release/local-runtime/sunshine.conf`；
它是独立的开发运行资料，首次使用需建立该实例自己的管理员和配对。

本机任务不执行 Windows 服务安装，也不自动停止其他实例。目标主机的服务注册仍应在部署预检和便携验证通过后，
由管理员在目标机器上明确执行。[部署与回退流程](deployment.md)说明了安装脚本的实际行为。

## 部署到没有开发环境的 RTX 30/50 机器

完整解压 Release ZIP，保留 `sunshine.exe`、`zlib1.dll`、`assets`、`tools`、`scripts`、许可证和文档。
该机器无需安装 IDE、MSYS2、Qt、Node 或 Python 来运行当前一期 DDX/NVENC 路径；需要支持具体 GPU 的 Nvidia 驱动和有效 Windows 桌面。
先在包根运行预检，`$package` 为实际解压目录，`$revision` 为该包实际的完整 40 位源码提交号（从产物指纹取得）：

```powershell
$package = Read-Host '输入 sunshine.exe 所在的完整解压目录'
$revision = Read-Host '输入随包 manifest 记录的完整 40 位 sourceCommit'
powershell.exe -NoProfile -File .\tools\denbar\verify-install.ps1 -Mode Preflight -InstallRoot $package -PackageRevision $revision
```

确认服务及端口没有冲突后，使用 `tools/dxgi-info.exe` 和 `audio-info.exe` 记录实际设备。

在独立测试目录验证便携程序及 Moonlight 图像、音频、输入，再选择固定的正式目录，例如 `C:/Program Files/DenbarStream`。
以管理员身份操作服务目录与安装脚本，保留包内完整结构。现有 Windows 服务包装器固定使用程序旁的 config 目录，
不转发自定义配置路径。主机应使用自己的账号、证书、私钥和配对状态；不要复制开发机的这些文件。
若配置中含应用、证书或日志的绝对路径，必须调整为目标机器的实际路径。

默认路径为：

```text
C:\Program Files\DenbarStream\sunshine.exe
C:\Program Files\DenbarStream\config\sunshine.conf
C:\Program Files\DenbarStream\config\denbar-profiles.json
```

前台命令指定其他 `sunshine.conf` 时，Denbar profile 位于那个文件的同目录；其他数据文件的默认路径并不会全部随之切换。
主机管理入口是目标机器本地的 `https://localhost:47990`；客户端使用目标机器的局域网地址。

## SYSTEM 服务的按需启动和停止

新 ZIP 提供根目录安装、启动、停止、查询及恢复入口，完整说明见 [一键 SYSTEM 服务部署](windows-service.md)。
新工具通过受保护的机器记录管理安装，不会自动接管本机先前手动登记的服务。

需要控制管理员窗口及 UAC 安全桌面时，使用现有 `tools/sunshinesvc.exe` 服务启动器。
服务名称固定为 `SunshineService`，设为 `Manual`（手动）时，不随 Windows 开机自动启动；
启动后持续运行，关闭浏览器管理页面不会停止服务。
首次部署应先备份完整配置，将完整包和配置部署到普通用户不可修改的受保护目录，再注册服务。

安装完成后，在管理员 PowerShell 中按需启动、查询和停止：

```powershell
Start-Service -Name SunshineService
Get-Service -Name SunshineService | Select-Object Name, Status, StartType
# 先正常结束客户端串流，再停止服务。
Stop-Service -Name SunshineService
```

程序还提供 `--shortcut` 入口。例如，本机批准的版本目录为：

```powershell
& 'C:\Program Files\DenbarStream\8e0f9b4b\sunshine.exe' --shortcut
```

该入口在服务未启动时请求 Windows 提权并启动服务，服务已运行时不会额外启动普通 Sunshine 实例。
可创建以此 EXE 为目标、参数为 `--shortcut` 的桌面快捷方式；日常使用该快捷方式即可。
服务模式仍使用程序旁的完整 `config` 目录，不更换账号、证书或配对。

优先在断开客户端后通过托盘 Quit 正常退出。托盘 Restart 会重新启动服务子进程，
不能把它当成停止服务；直接结束 Sunshine 子进程也可能被启动器重新拉起。

## 完整 Nvidia profile：1080p60 与 1440p240

完整磁盘示例见 [nvidia-phase1-profile.json](nvidia-phase1-profile.json)。它是服务端 `denbar-profiles.json` 格式：
顶层含 `schemaVersion`、`activeProfileId` 和 `profiles`。

推荐在管理页面 `/denbar` 中应用配置：将示例的 `profiles[0]` 单个对象粘贴到编辑器，而不是整个磁盘封装。
管理接口使用 `{expectedRevision, profile}` 并受认证、CSRF 和会话互斥保护；服务端生成新 revision，受控重启后验证生效。
运行期间不要直接改磁盘文件绕过事务。仅在实例已停止、完成备份且没有未完成事务时，才按磁盘格式初始化新机器的 profile 文件。
导出的 `host-profile.json` 只有公开客户端能力，不能用它代替服务端配置。

示例中关键配置为：

- `capture: "ddx"`：使用一期 DDX 采集路径。
- `encoder: "nvenc"`：请求 Nvidia 硬件编码，不能继续使用开发机的 `quicksync`。
- `adapterName`、`outputId`：初始为空时允许自动选择；也可填写目标机器实际 DXGI 名称和输出标识。
  不要复制 Intel 名称或猜测 DISPLAY1。多 GPU 机器尤其需要确认显示输出由目标 Nvidia GPU 驱动。
- `requireHardware: true`：要求实际硬件会话。设成 false 在一期也不会允许软件回退。
- `allowExperimental: true`：测试环境显式开放实验档位；这不会授予 Verified 资格。
- `allowedModes`：示例含 HEVC 1920×1080@60、上限 40000 Kbps，以及 HEVC 2560×1440@240、上限 100000 Kbps。
  上限是准入策略示例，需按网络和目标硬件实测调整，不能把它当作已达到的编码或网络性能。
- `qualification: "Experimental"`、`qualificationId: ""`：两种模式均尚待实测。
  不能仅改成 Verified 或填入任意 ID 来冒充验收证据。

客户端需请求允许的完整组合。先用 1080p60、20000 Kbps 建立基线，再切换 2560×1440、240 fps 的实验请求。
增加 profile 档位不会自动将 Windows 显示器设为 240 Hz，也不会改变客户端实际解码/呈现能力。
如果源显示输出、动态内容或显示端没有对应能力，收到目标帧率参数也不能证明真实吞吐。
每台主机应用后重新导出自己的 `host-profile.json`；profile revision 变化后让客户端刷新能力清单。

测试 300 fps 时，可在 `/denbar` 复制 1440p240 档位并将副本的 `fps` 改为 `300`。保留 `qualification` 为
`Experimental`、`qualificationId` 为空，并启用 `allowExperimental`。应用后重新导出 `host-profile.json`，
由客户端请求 HEVC、2560×1440 和 300 fps。记录诊断里的 `runId`、请求与编码器的 `targetFps`，再测量实际帧率。

## 1440p560 实验档位

结束串流后，在 `/denbar` 的 `allowedModes` 中加入以下对象，保留已有档位，并设置 `allowExperimental` 为 `true`。

```json
{
  "codec": "hevc",
  "width": 2560,
  "height": 1440,
  "fps": 560,
  "maxBitrateKbps": 100000,
  "qualification": "Experimental",
  "qualificationId": ""
}
```

应用后重新导出 `host-profile.json`，让客户端刷新能力并发起新的 SDR HEVC 4:2:0 会话。客户端须发送 `mode=2560x1440x560` 和 RTSP `maxFPS:560`，请求码率须符合该档位。若发送对应的 `clientRefreshRateX100`，560 fps 表示为 `56000`。
在诊断页确认 `targetFps=560` 后，用持续变化的画面核对 `captureFps`、`sendFps` 和客户端呈现帧率。`targetFps` 表示配置目标，采集、编码和呈现能力以实机测量为准。
若启用了 Sunshine 的自动刷新率设置，launch 会请求对应的 560 Hz 显示模式。请以 Windows 和 Sunshine 日志报告的实际源显示刷新率为准。
回退到帧率上限为 300 的版本前，先确认所有 profile 都已移除超过 300 fps 的档位并完成配置事务。

## 3840×2160 实验档位

升级到支持 3840×2160 的版本后，可在 `/denbar` 的 `allowedModes` 中加入以下 4K60 实验档位。

```json
{
  "codec": "hevc",
  "width": 3840,
  "height": 2160,
  "fps": 60,
  "maxBitrateKbps": 100000,
  "qualification": "Experimental",
  "qualificationId": ""
}
```

开启 `allowExperimental`，应用后重新导出 `host-profile.json`，让客户端请求同一档位。4K 档位的实际采集、编码和呈现帧率由目标机实测。
回退到分辨率上限为 2560×1440 的版本前，先确认 `denbar-profiles.json` 中所有 profile 的档位都在旧版范围内，并确认 profile 事务已完成。

## actualEncoder 与 hardware 是实测输出

认证 GET `/api/denbar/diagnostics` 返回实际观察值。以下字段不是 profile 配置项，不能手动设置：

- `selection.actualEncoder`：Nvidia 目标应实测为 `nvenc`。
- `selection.hardware`：成功创建实际硬件编码会话后应为 true。
- `selection.captureAdapter`、`encodeAdapter`：实际 GPU 名称；`captureAdapterId` 与 `encodeAdapterId` 是实际身份，两者必须相等。
  名称相同但 LUID 不同也不能通过严格校验。
- `requestedMedia.width/height/targetFps`：客户端原始请求，例如 2560、1440、240。
- `encoderConfiguration.width/height/targetFps`：成功创建的编码器配置。
  编码预算可能因协议开销低于请求码率，报告分别保留两者。
- `runId`：每次新 launch/resume 的关联代号，客户端报告和动态帧采样使用同一个值。

profile 使用 `fps`，诊断使用 `targetFps`。`actualEncoder: "nvenc"`、`hardware: true` 和 `targetFps: 240`
都不能单独证明每秒有 240 个不同帧到达或物理上屏。
必须完成真实动态帧号、分层统计和硬件测量，并覆盖产品的 Qt 菜单/提示、热稳态和恢复流程后，才能授予匹配硬件/驱动/显示指纹的 Verified 资格。
当前 RTX 30/50 和 1440p240 仍保留待测状态。

## 4K120 主机帧率日志

结束旧串流后，使用新的 `/launch` 请求 HEVC、3840×2160、120 fps。测试时保持桌面内容持续变化，并记录本次 `runId`。
视频通道建立后，Sunshine 以 `Info` 级别每约 10 秒输出一行 `Denbar stream metrics`。每行使用 `windowSeconds` 的实际时长计算帧率，停止时只保留已输出的完整窗口。

- `captureFps` 是采集线程交付的桌面新帧率。DDX 的 `desktopUpdated` 和 `pointerOnly` 分别统计桌面更新帧和仅鼠标更新帧，`captured` 为两者合计。
- `ddxPollTimeouts` 和 `ddxWaitTimeouts` 分别统计 `AcquireNextFrame` 的 0 ms 轮询和 200 ms 等待返回 `DXGI_ERROR_WAIT_TIMEOUT` 的次数。一次轮询超时表示该采样时刻还没有可取的更新。连续等待超时表示 Windows 在等待期间没有交付可取的更新。[Microsoft AcquireNextFrame 文档](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgioutputduplication-acquirenextframe)
- `ddxAccumulatedFrames` 和 `ddxAccumulatedMax` 是每次成功取帧时 Windows 报告的 `AccumulatedFrames` 的窗口总和与峰值。`ddxAccumulatedExtraFrames` 累加每次大于 1 的部分，例如返回 3 时累加 2。仅鼠标更新的取帧报告 0。额外帧数升高表示多次桌面更新积累到一次取帧。[Microsoft DXGI_OUTDUPL_FRAME_INFO 文档](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/ns-dxgi1_2-dxgi_outdupl_frame_info)
- `ddxPacingMisses` 是采集线程发现原定取帧时刻已到、因而放弃当前节拍并重新等待取帧的次数。低 `captureFps` 时，等待超时增加且额外帧数与节拍错过次数低，表示窗口内可取的更新少。额外帧数或节拍错过次数升高时，可继续查采集调度和桌面更新积累。保持动态画面并比较同一 `runId` 的连续窗口。
- `nvencAvgMs` 和 `nvencMaxMs` 是成功的 `encode_frame()` 调用的平均和最大耗时，包含提交与读取码流，排除调用前的图像转换和调用后的发送。`nvencSamples` 和 `nvencFailures` 分别记录成功和失败次数。零样本窗口的耗时为 `unknown`。
- `nvencMapAvgMs` / `nvencMapMaxMs` 测量 `nvEncMapInputResource`，`nvencSubmitAvgMs` / `nvencSubmitMaxMs` 测量 `nvEncEncodePicture`，`nvencWaitAvgMs` / `nvencWaitMaxMs` 测量异步完成事件等待，`nvencBitstreamAvgMs` / `nvencBitstreamMaxMs` 测量锁定输出和复制码流。对应的 `nvencMapSamples`、`nvencSubmitSamples`、`nvencWaitSamples` 和 `nvencBitstreamSamples` 是各阶段的样本数。阶段统计取自成功产出码流的调用。同步编码的异步等待样本数为 0，耗时为 `unknown`。整次调用还包含输入同步、解锁、解除映射及其他开销。
- `sendFps` 按本机套接字成功提交全部视频分片的帧数 `sent` 计算。`sendFailures` 是提交失败的帧数。`repeated` 是 `sent` 中缺少新采集时间戳的补帧数，包含可能发出的起始占位帧。客户端的实际接收、解码和呈现帧率由客户端独立记录。
- `Denbar DDX reinit` 在触发重建时记录 `runId`、`outputId` 和 `reason`。`reason` 可标识 DXGI 工厂状态变化、DDX 取帧或释放失败、采集尺寸或格式变化，以及切换显示输出。它表示触发重建的条件，显示器或驱动事件可结合前后日志判断。

在主机 Web 管理页的 Troubleshooting 日志中查找本次 `runId`，也可对导出的日志文件筛选。

```powershell
$runId = '<本次 launch 的 runId>'
$logPath = '<导出的主机日志文件>'
Select-String -LiteralPath $logPath -SimpleMatch "Denbar stream metrics runId=$runId", "Denbar DDX reinit runId=$runId"
```
