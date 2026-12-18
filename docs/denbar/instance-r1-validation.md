# Windows 实例 r1 验证记录

**READY_FOR_JAVA_V1_INSTANCE** 仅表示本端可以在负责人授权的联调窗口内运行回环模拟端。当前没有 Java 窗口、已部署的本轮版本或真机 J1 结论。实验子协议保持关闭。

## 可复核版本

分支 `codex/denbar-stream-integration`。本轮起点 `0154ebad4eb129efb05797ba3575d15dbf8d2616`，构建源码 `2a8c25b76d9e80115fe29404e74f140f0d9b9a79`。后续提交只包含测试与交接记录。材料来源、两份 ZIP 摘要、Java 提交号和 18 份 Schema、22 份示例的分组摘要见[交接记录](instance-r1.md)。S2/W2/B2 尚未固定为获批的三端组合。

- J0 使用 `instance-access-r1`，协议文档 v0.1，信封 `v=1`。A 包外层和 44 项内部校验均通过。B 包 `lab-r1 / d1-replay-r1` 外层和 7 项内部校验均通过，状态 `pending / offline-only`。
- W1 主要提交为 `72842cae`、`0fd4c303`、`58932e22`、`b3073793`、`0c1822e0`。独立 CA 与中文路径回归为 `b6ee4c03`，Windows 账本可写性与单写入者回归为 `7bc9714f`。
- W2 离线状态机与回放为 `5bdd1b27`、`60b337f0`。J1 桌面传输回归为 `6d93955f`。交接说明与打包修正为 `eaab50f6`、`2a8c25b7`。

本机交付目录为 `cmake-build-workflow/handoff-r1/2a8c25b7/`。先比对 `SHA256SUMS` 的 SHA-256 `0614983c7d4ae466e2c54697bbb4424c9368be9a59fb0c31c3958579f2d8258b`，再在目录内逐项核对。下表为各 ZIP 内实际 PE 的版本和摘要。服务和模拟端必须分开解压。

| ZIP 文件及其 SHA-256 | 程序、产品版本及其 SHA-256 | 运行范围 |
| --- | --- | --- |
| `denbar-instance-0.2.0-2a8c25b7-loopback-win64.zip`<br>`a466d168ab2b15b2401404ce8c17f9040fdb149c77bd4a0760e8e4bc90b49128` | `denbar-instance-test-peer.exe` 0.2.0<br>`2ec164e1582506f9b618270f87d34a2eeb4f590257099e50999ba85b343b8f0e` | 已从解压包运行，下一场仅使用此包 |
| `denbar-instance-0.2.0-2a8c25b7-service-win64.zip`<br>`f6eeb25e7f5e54881b9a64b49977a95843f8b48581bf097ded845ba5ef4f1659` | `denbar-instance.exe` 0.2.0<br>`0254ddd3675349ac17e6421b8c132f056d9178f367b582812523e44438305522` | 已运行参数拒绝和采集探针，未注册或启动 Windows 服务 |
| `denbar-stream-2a8c25b7-win64-dev.zip`<br>`c1c76c36f88761c39664b2c6bff55f5a25f5dce44932b5f5d88b490adb668580` | `denbar-stream.exe` 0.0.0-2a8c25b7<br>`33781fe90a8c393ce7d946ab86a4f9f1cce5761f2892402cdc79233f3d290d4b` | Release 打包，未部署或启动此 EXE |

两个实例包各含 18 个已核对文件和内部清单。仅模拟端有 `--simulate-v1` 和 `--enroll-v1`。两程序均未发现草案动作名或实验子协议字符串，运行测试未观察到相应协商和发送。媒体包来自仓内独立干净源码副本，清单 `sourceDirty=false`。189 个文件与清单逐个匹配。分发程序与打包前程序的代码、只读数据和资源节相同。发布摘要以 ZIP 内文件为准。

`denbar-instance-r1-evidence-2a8c25b7.zip` 的 SHA-256 为 `a99dc4c0d9d3740ee8c7b8bc3c4535d875acac1a229937977c4f6ec5c8c4a07f`。包含 `r1/validation.json` 的脱敏计数、[模板](r1/role.template.json)、[逐场景结果](r1/projections.csv)、`r1/media-loopback.json` 与四份[合成媒体字段样例](j1-handoff.md)。后者用于解释登记字段和 XML，与本次回环各自独立。回环 JSON 的 SHA-256 为 `e9149c3ddc00186bd45117c00388fd5f2f18a51d29d754c63194d6fcd6e8e177`。证据不含可登录资料或本场原始报文。构建物和临时日志保存在 Git 忽略的目录。

## 自动化和本机回环

以下本机日志名均相对于 `cmake-build-workflow/`，只供本机复核。外发材料限已审核的脱敏证据。所有原生测试使用 `tests_common.h`。

| 验证 | 通过 | 失败 | 跳过或限制 | 本机定位 |
| --- | ---: | ---: | --- | --- |
| 变更前 Denbar 基线 | 224 | 0 | 1 个实机编码用例 | `r1-baseline.log` |
| 最终 `test_sunshine` 全量 | 1168 | 0 | 13 项，见下文 | `r1-frozen-all.xml` |
| PowerShell | 11 组 | 0 | 含 service-image、direct-desktop、凭据、ACL、安装镜像与证据校验，操作使用隔离替身 | `r1-powershell-frozen.log` |
| 解压包回环网关 | 2 套 | 0 | Python mTLS 网关与 Windows 原生进程，未运行 Java | `r1-shipped-storage.log` |
| A 包实际编解码 | 22 | 0 | 14 个入站、8 个出站，包含 4 个错误响应 | `r1-frozen-replay.log` |
| B 包 Windows 投影 | 45 | 0 | 681 步，另拒绝 23 个篡改投影 | `r1-frozen-replay.log` |

全量结果含实例 87 通过、1 跳过，D1 定向与参数化用例 53 通过，HTTPS 9 通过，配对窗口 24 通过、1 跳过。13 个跳过项包括托盘配置、真实桌面编码、A 包专用入口、授权虚拟手柄各 1 项，NVENC 与 AMD VCE 各 1 项，6 项 Windows 不适用的 Flatpak 条目，以及 1 项按预期失败规则标为 XPASS 的外部命令。A 包专用入口随后在带输入的回放中通过，保留全量报告原计数。

- 角色文件预检接受 2 个有效变体、拒绝 25 个无效变体，无账本写入。错误服务端 CA、主机名、客户端 CA 和 HTTP 升级全部拒绝。另以不同的网关 CA 和主机 CA、中文及空格相对路径验证两次 TLS SNI 和重启去重。仅保留 Windows 系统搜索路径也通过。Windows 只读账本与第二写入进程均在连接前被拒绝，原进程仍可发送心跳。模拟端使用隔离账本，服务版拒绝模拟参数。
- `hello` 为首包。错误响应关联、过早指令和二进制帧均未启动可接单循环。`hello` 重试保留完整内容。合成观测覆盖媒体进程停止、不可捕获、不可写、旧授权和观测未知。只暂停健康 15.41 秒时仍收到 16 次心跳，模拟端保留本局并允许回收。15 秒边界通过本地时钟断言，Java 实际停派待验证。
- 仅从本次解压包测量。`cmd.prepare`、`cmd.recycle`、`cmd.restore` 分别记录 ACK 与结果用时 1.36 / 2659.15、2.32 / 29.94、1.34 / 30.23，单位毫秒。准备故意延迟执行。单次时延供排查顺序和预算，不用于性能承诺。`instance_access.py` 捕获的 267 个 v1 测试帧通过 AJV 2020 校验，实验帧为零。
- 执行前写回执，执行后先写结果。换外层 ID、重复投递、断线、丢结果与重启均未重复执行。模拟还原更换虚拟启动标记、递增镜像代次并复查状态。已确认但执行状态不明、业务冲突和超期保持隔离。没有真实重启或保档操作。

## W2 与 J1 离线证据

`instance_replay.py` 调用每个场景的 `replay(case, "instance")`，将数据送入原生状态机逐步对照。410 步实例预期、269 步 Java 入站和 2 步本地断言合计 681 步。679 个帧中，389 个为 v1，290 个为草案，含 3 个预期格式错误。总计执行 21 次模拟准备、21 次开窗、9 次授权、8 次确认撤权、8 次回收和 8 次终态。16 个分支只给出注册前缀。没有跳过实例投影，未将这些分支推定为完整桌面会话。

1. `j1-two-clicks` 逐步核对 35 个实例步骤，同时只读对照盒子投影。夹具的首击前缀未出现准备、窗口或目标。真实登录和页面行为需盒子端另证。首次点击排队后取消，复查 `ENDED` 后才恢复资格。第二次为新局，单次准备、开窗、授权、撤权、回收和终态。这里的恢复资格仅为夹具断言。
2. 仅按原命令与会话查询上下文，单调时钟每秒分配新请求号。对照资产、启动、租约、尝试、媒体身份、版本、档位、来源、客户摘要与绝对截止。`201 waiting` 后先记实际截止，再确认 `window_open`，随后发准备成功，配对独立进行。重放、409、丢响应均未另开或续期。
3. 原窗口为 `paired`，复核客户唯一、启用、UUID 对应、桌面角色、预登记客户证书和无直连来源才允许 `authorized`。`generic-only`、`wrong-client`、旧启动、错误来源、错证书、过期和角色冲突均未取得授权。`no-capability` 与 `pending-save` 在包中只有注册前缀，另用本地拒绝用例核对。
4. `revoke` 立即冻结，按原会话和原 UUID 关窗、撤权并检查持久结果、流、输入和旧证书。关窗 404 单独不足为据。关窗撞上配对时重新确认归属。503、状态为假、保档待决、异常或证据不全均隔离。`revoke-unknown` 只重试原客户，未确认撤权和终态。`cmd.recycle` 在已确认撤权后才关闭一次原入口，继续核对 `closed`，停派待人工复核。
5. 另在 `test_sunshine` 内使用回环管理 HTTPS、合成配对、加密 RTSP 和合成音视频包。命令跨重启重投，开窗、报告、授权、关窗、定向撤权和关闭入口各一次。`CLIENT_CONNECTED` 来源为 ENet 控制连接，`FIRST_FRAME` 来源为完整视频发送。`grace-stop` 核对自然断连。主动撤权的断流作为本地证据记录，不增发回放中不存在的帧。撤权早于回收，重读后旧证书在两个新连接查询应用列表和主机信息时，XML 状态均为 401。客户和流清零，输入空闲，应用编号为 0，未恢复派发。
6. `j1_samples.py` 与 `j1_export_checks.py --full` 核对历史样例和新回环证据。8 个历史文件及 27 个场景通过检查，29 个导出篡改和 4 个场景篡改被拒。此处与 B 包分支不相加。

## Q17 及未验证项目

开发机为 Windows 11 专业版 x64，10.0.26300。Intel UHD Graphics 730，驱动 32.0.101.7085，当前显示模式 1920×1080 60 Hz。媒体服务构建未在目标主机启动。本地服务版实例执行 `--capture-probe` 返回 1。当前进程令牌类型为 Limited，未通过普通账号检查，未进入桌面复制。未绕过账号检查。

`EncoderVariants/EncoderTest.ValidateEncoder` 的 Quick Sync 和软件编码器可用性检查通过，仅执行 `video::validate_encoder` 的夹具检查。 合成音视频和输入空闲检查无法证明真实桌面可采集、无盒子时能编码首帧、输入可用或盒子能显示。目标机媒体身份、实测 HTTP/HTTPS 端口、盒子来源、预登记两端证书、实际串流、音画与键鼠均未验证。`LAB_1080P60` 只在离线夹具中模拟，仍需目标机实测 HEVC 1920×1080、60 fps、20000 kbps 并由 Java 登记。

## 复核和后续窗口

[离线命令与本端安全启动模板](instance-r1.md)给出了预检、首次登记、启动和停止步骤。`develop.ps1` 内部使用 MSYS2 UCRT64。复验须匹配上面的测试版本和已核验的程序。在仓库根目录的新 PowerShell 会话复验。先将已核对的回环 ZIP 解到仓内 `cmake-build-workflow/r1-loopback-2a8c25b7/`，选择未占用的输出文件名。

```powershell
$msys = 'C:\msys64\msys2_shell.cmd'
$env:DENBAR_NATIVE_NODE = (Get-Command node.exe).Source
$env:GTEST_FILTER = '*'
$env:GTEST_OUTPUT = 'xml:../../cmake-build-workflow/r1-repeat.xml'
.\tools\denbar\develop.ps1 -Action Test -Variant Tests *> cmake-build-workflow/r1-repeat.log
if (-not $?) { throw 'Native regression failed' }
Remove-Item -LiteralPath Env:GTEST_FILTER,Env:GTEST_OUTPUT
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/instance_replay.py cmake-build-denbar/tests/test_sunshine.exe'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/instance_access.py cmake-build-workflow/r1-loopback-2a8c25b7/denbar-instance-test-peer.exe'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/instance_interop.py cmake-build-workflow/r1-loopback-2a8c25b7/denbar-instance-test-peer.exe'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/j1_samples.py cmake-build-workflow/r1-repeat.log --transport-xml cmake-build-workflow/r1-repeat.xml --transport-out cmake-build-workflow/r1-repeat-loopback.json'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/j1_export_checks.py cmake-build-workflow/r1-repeat.xml --full'
```

媒体包使用 `.\tools\denbar\develop.ps1 -Action Package -Variant Release`，`DENBAR_FFMPEG_ROOT` 指向仓内已有、匹配依赖清单的 FFmpeg。实例两个目标以 Release 构建，分别设置 `DENBAR_TEST_PEER=ON` 和 `OFF`，均为 `DENBAR_LAB_GAME=OFF`。打包、运行与验证完全分离。

- `uv sync --locked`、`uv run --locked lb-update-clang-format`、严格 Doxygen 文档构建和 `git diff --check` 通过。`cmake-lint` 默认设置报告 80 列和换行样式差异。在 LF 副本上以 4 空格、120 列复检，3 个改动的 CMake 文件变更前后均通过。
- GCOV 合并全量、A/B 回放及带插桩的模拟端进程，对照本轮起点，8 个改动的 C++ 实现文件中有 507/513 条编译器标记的改动行命中，约 98.83%。`lease.cpp`、`recycle.cpp`、`simulator.cpp` 分别命中 451/451、119/119、80/80。未命中 `identity.cpp` 第 72 行及 `main.cpp` 第 187、196、200、352、372 行，涉及括号、回调声明和未协商能力的断线路径。未统计服务版独有代码和头文件。
- 申请预留 20 分钟。由 `denbar-service` 会话运行 `scripts/dev-interop.sh instance`，与模拟盒子验普通 v1。Java 模拟联调和目标 Windows / RK3576 联调均为 0 次。负责人通过获准渠道仅交付本场实例资料。拓扑需同机 IPv4 回环，或经负责人确认的本机回环转发，保持网关名称、证书和来源校验。本轮未开启 Java 窗口、操作共享设备或协商草案能力。
- 回退时先结束本局并核对回执，创建 `stop-peer` 正常退出，保留本场账本隔离核账。没有部署或派发变更。真机 J1 另待契约批准、版本和隔离条件齐备，不计入 V4。
