# Windows 实例 r1 接入与 D1 离线回放

[本轮验证记录](instance-r1-validation.md)列出构建源码、程序摘要、实际测试计数、Q17 限制和复核命令。

**适用范围为 J0、W1 和 W2 离线验证。** 负责人可协调普通 v1 的 instance 模拟窗口。运行 `denbar-instance-test-peer.exe`，由 Java 会话管理网关和模拟盒子。该进程只访问本机 IPv4 回环，使用独立的虚拟镜像和账本。`denbar-instance.exe` 是单独的 Windows 服务构建。两者均未部署。

本轮不开放 `denbar.lab.r1.d1`。两种构建都不请求该子协议，不向默认 v1 通道注册或发送实验动作。D1 的类型、动作映射与本地证据仅用于离线测试。真机 J1 需要另行批准实验契约、固定 S2/W2/B2 同版并具备隔离条件。D2、连续十局、单款游戏、正式换客与 V4 验收均在本轮范围外。

## J0 资料与来源

| 本仓根目录的只读资料 | 预期 SHA-256 | 独立校验 |
| --- | --- | --- |
| `denbar-service-instance-access-r1.zip` | `d634502871cf3b56c2fcac4006a4cb1144b006d6b68e81ade72dfd1f77f3fd3c` | 44 个成员文件逐一匹配，清单本身摘要 `cc0a2304ae9617e93f52475d5073928d5f8d9afbe3b276c77e0d988dc39aec63` |
| `denbar-service-lab-r1-d1-replay-r1.zip` | `8a09cca497d6c017597022c9c25821a6fef00e6e47bd027058b95af15a9801a8` | 7 个成员文件逐一匹配，清单本身摘要 `e1a1303eae2d4f7649bb41fb47165f471abde589849bdc316601b3e112ac67a1` |

- A 包为 `instance-access-r1`，文档 v0.1，信封 `v=1`。Java main 导出基线 `ade26d377d7f6b2fa6d51f30fee1f2a2f1073aec`，实例 Schema 与原始示例最近修改 `bc2181c2ca0cf64788fd5513bf227aaa8d05669b`。ZIP 为本地脱敏导出，无独立提交。
- 按 A 包 `source.json` 的目录算法，18 份 Schema 摘要为 `b4c26e6f8e29d9670c8609cb14d3ccf8e285eea230ab9c4a0c0e7076f17a6993`。22 份原始示例为 `cd39a590063bfaeef2f96f82323128a9e80bb0cf2781e596ff3d9c855c4f7faf`，脱敏导出为 `b361fa5ec44db276d7137ca3b47003449ad6fcdf621f865b2469a586ae6dbdbc`。
- B 包为 `lab-r1 / d1-replay-r1`，状态 `pending / offline-only`。原稿 `4101aad3bc6353901cf440db889b3a2cc6a8ec7f`。补件提交 `24c32ec11c1b61275421992b2fdc69a56759ae5c` 由负责人交接，包内未独立声明该提交。未访问 Java 工作树。
- [脱敏形状模板](r1/role.template.json)与 A 包字节相同，摘要 `4c888cdeca62bb7645e4ab59c25b448accbb6c29e3ef5ead9586075bfcba0f8a`，端口无效。[逐场景计数](r1/projections.csv)只含分支名和数字，摘要 `f79bd6a9b1dcdaa1d15773e8be3a309115db1136835d03155a9d0ecbc231ef74`。两者可按[清单](r1/SHA256SUMS)复核。原包、临时解包目录、原始帧与本场资料均不入库。

## W1 窗口交接

### 领取与拓扑

1. 建议预留 20 分钟，先核对窗口标识、精确构建摘要、UTC 时钟和网络来源。由 `denbar-service` 会话开启 `scripts/dev-interop.sh instance`，对端使用模拟盒子。本仓不操作 Java、RK3576、共享主机、设备版本或派发资格。
2. Windows 端只接收本场 instance 角色文件及它引用的三份材料。由负责人通过获准的加密通道交付到独立、可写、仅本次普通合成账号与管理主体可访问的本机目录。程序及其配套 DLL 单独解包并逐个核对摘要。禁止把联调资料放到源码区、聊天、日志、截图、参数、环境变量值或发布包中。无需盒子身份、管理凭据、整套运行目录或真实账号。
3. 在角色文件所在目录解析 `rootCertificate`、`host.certificate` 和 `host.privateKey` 的相对引用。保留 PEM 链顺序和完整 `gateway.instanceUrl`。网关信任锚只校验网关，主机叶 CN 与 `host.assetId` 大小写完全一致，主机链限客户端用途。校验有效期、密钥匹配、TLS 名称和网关证书链。没有 Bearer、激活或登录流程。
4. 网关与实例应在同一台机器，或由负责人确认允许的本机回环转发，保留原端口、TLS 名称、`/ws/instance` 和网关来源网段校验。另一台机器上的 `localhost` 无法直接互通。测试端只允许 `localhost` 和 `127.0.0.1`，底层固定连接 `127.0.0.1`，不改地址、不外放端口、不关闭 TLS 校验。
5. Windows 不会主动开启窗口。负责人确认就绪后，在受控终端使用以下模板。`$Peer` 指向已核验的模拟端绝对路径，`$InstanceDirectory` 指向本场的受限目录。预检仅在本机读文件，退出码为零不代表网关已接受。

```powershell
Push-Location -LiteralPath $InstanceDirectory
try {
    & $Peer --check-role
    if ($LASTEXITCODE -ne 0) { throw 'Instance role rejected' }
    # 仅限获准的新场次首次登记。重启同场进程须跳过这两行。
    & $Peer --enroll-v1
    if ($LASTEXITCODE -ne 0) { throw 'New enrollment failed' }
    # 仅在 Java 负责人确认窗口开启后执行。
    & $Peer --simulate-v1
    if ($LASTEXITCODE -ne 0) { throw 'Instance initialization failed' }
} finally {
    Pop-Location
}
```

同一场次重新连接只使用同目录和 `--simulate-v1`。停止时在该目录新建空文件 `stop-peer` 并等待退出，重开本场前只处理确认归属的停止标记。留存原账本及保护材料对账。窗口重置、资产、证书或端点变更时重新领取全套本场材料，使用全新目录。禁止用旧密钥、清空账本或回灌旧快照来绕过隔离。

### 可观察行为

- 独立模拟模式要求 `simulator-game` 和版本字符串 `v1`。拒绝混入普通服务的登记和账本。首次以 `hello` 发送登记资产、IPv4、模拟 GPU、程序版本、安装清单和已有的最近完成指令。只有 `hello.result` 的 `re` 匹配且 `code=0` 才启动正常循环。超时重发原请求及其完整内容，重新连接生成新注册号。
- `ping` 每秒一次，`health` 每 5 秒或状态改变时发送。实际 Windows 服务的 `sunshineRunning` 来自媒体映像进程检查，包装器存活不能说明可用。回环端以模拟媒体进程状态供测试，禁止将其健康或自检结果作为真实主机证据。自检以 `SELF_CHECK_PASSED` 或 `SELF_CHECK_FAILED` 通知，证据无效时禁止执行新准备。
- 仅在获准的模拟测试目录内，空标记 `pause-health` 只暂停健康上报，不改变媒体或发出额外的自检失败。心跳继续，模拟端拒绝新准备，原局仍可回收。Java 侧须从最后有效健康计时，满 15 秒确认暂停新单，并确认在局未被立即清除。恢复上报后重新检查资格。`probe-unavailable` 模拟本地观测失败，自检失败且不报告未知健康。`media-stopped`、`no-console`、`unwritable` 和 `legacy-trust` 分别模拟其他异常，均不操作真实服务、桌面或信任库。
- SQLite 使用独占锁和 FULL 同步。`commandId`、动作、会话和规范化负载的带密钥摘要先落盘，5 秒内回 `cmd.ack`，执行结果先持久化再发 `cmd.result`。两者仅以 `payload.commandId` 关联，不带 `re`。不存原始帧、配对码或传输地址。换外层编号、丢结果、进程重启均查原记录。冲突、超期、已收未完成或状态不明时隔离。断线按 1、2、4、8 秒等递增退避并加抖动，封顶 30 秒。
- 准备 90 秒，回收和还原各 600 秒。模拟还原要求已回收，递增虚拟镜像代次，更换虚拟启动标记并重做自检。回收本身不满足还原条件。模拟模式不访问媒体管理接口，不进行真实配对、存档传输、重启或启动游戏。D1 路径拒绝 `cmd.restore`。

## W2 仅离线

仓库脚本 `tests/denbar/instance_replay.py` 调用 `replay(case, "instance")`。每条 Java 入站通过原生解析，peer 预期对照实际注册通道、命令账本、租约回调和媒体观测，`local` 单独验证且不生成报文。三项草案动作仅在测试中比较，不实现盒子动作。每条 `expect` 都由独立计算的判断对照。静态时钟与标识来自回放，外部依赖使用测试替身。交接包省略了连续轮询，独立单测验证每秒的新查询与迟到响应拒绝。

### 按局开放和撤销

1. `lab.hostEvidence` 核对本次启动与注册、健康、资产、媒体身份、两端口、活动桌面、可捕获、持久性和残留。`LAB_1080P60` 只在夹具中模拟已登记。`LAB_DESKTOP → desktop → "7608024"` 是唯一映射。
2. 收到有效 `cmd.prepare`，先持久化并 ACK，再以 `commandId + sessionId` 查询 `lab.prepareContext`。每秒发起新查询，响应只关联当前请求。校验启动、租约、尝试、资产、主机、版本、角色、档位、可信来源、预登记客户证书和 UTC 毫秒期限。消息与业务编号沿用 26 位 ULID。媒体 UUID 按媒体端原值撤权。`attemptId` 只用于与 Java 核对。
3. 管理调用限本机。固定服务端叶，认证后获取 CSRF，变更时携带校验值。仅向开窗端点交 `sessionId, address, pin, ttlSeconds, entryType`。地址取 Windows 所见的盒子来源，四位字符串保留前导零，角色显式为 `desktop`。时限取 `min(120, floor((min(windowLimitAt, expiresAt) - now) / 1000))`，不足 1 秒拒绝。原窗口上限先写入账本，观察到的更短截止可收紧，禁止延长。
4. `201 waiting` 后持久记录截止，再用 `lab.pairingReport` 报 `window_open`。Java 完成持久确认才回准备成功，不等配对完成。409 或回包丢失只查原窗口，无法证明成功时冻结和收尾。重复报告使用原请求，不重开、不续期。
5. 原窗口必须是 `paired`。列表中只有一条启用的本局客户，角色与非空 UUID 匹配，没有直连来源，Moonlight 客户叶的 DER SHA-256 与预登记一致，才可报 `authorized`。客户叶与媒体服务端叶分别核对，禁止首次接触自动信任。按本机原 UUID 调管理端，仅草案对照使用小写规范形式。
6. 同一会话和串流记录 `CLIENT_CONNECTED`、`FIRST_FRAME` 和 `CLIENT_DISCONNECTED`。连接依据为 ENet 控制通道，首帧依据为完整视频发送。自然断流在 `grace-stop` 中对照，主动撤权导致的断流按本机核实结果留证，不向回放追加不存在的帧。实例发送首帧与盒子实际显示分开取证。
7. `hold` 不得延长原授权。`revoke` 先冻结新连接和输入，再只按原 `sessionId` 关窗。若握手先完成，从原窗口与持久客户列表复核归属，仅按原 `uuid` 撤权。404 单独不足以证明成功。只有持久列表无残留、旧证书被拒、流为零且输入空闲才报告 `revoked`。503、`status=false`、证据或归属不明均保持隔离，不清空信任库。
8. 有效 `cmd.recycle` 到达且已撤权确认，才在原入口归属明确、无保档要求时关闭一次，复读状态、完成本地复核并回结果。继续查询至 `closed`，人工核对后保持停派。未决档案留存隔离，禁止自动复用。

### 回放边界与拒绝样例

| 案例 | 本端观察 |
| --- | --- |
| `j1-two-clicks` | 35 个实例步骤。只读核对盒子投影的页面、首击排队、取消并复查 `ENDED`。首次不产生准备、窗口和目标。恢复资格是本地断言，第二击对应新局，准备、开窗、授权、撤权、回收和终态各一次。 |
| `prepare-redelivery`、`window-retry` | 同一业务命令换外层编号仍只开一次。第一分支止于重投，不补造成功回执。第二分支复用报告和确认，截止不变。 |
| `generic-only`、`early-authorize` | 只有通用结果或提前授权均无有效开窗和媒体目标。 |
| `wrong-client`、`window-expired` | 错客户不授权。窗口过期后不再接受握手，执行定向清理。 |
| `old-instance`、`host-unlinked` | 旧连接或健康引用不符，不能取得新授权。 |
| `revoke-unknown` | 原 UUID 两次失败，保持隔离，未回收、未确认终态。 |
| `pending-save`、`no-capability`、`unmeasured` | Windows 投影只含注册前缀，额外用原生命令注入验证拒绝。 |
| `grace-stop` | 实例自然断连事件和后续撤权均验证，主动停止不会覆盖断连来源。 |

共 410 步实例预期、269 步 Java 入站与 2 步本地断言。679 个帧含 389 个 v1 和 290 个实验草案帧，后者包含 3 个预期格式错误。45 个实例投影都执行，16 个只提供 8 步注册前缀。各分支分别验证到资料包给定的终点，不能将盒子专属结果、缺失步骤或共享前缀计为额外 Windows 实局。

## 本仓离线复验

在仓库根目录使用 Windows x64、MSYS2 UCRT64、已锁定的依赖、Python 和 Node。两份 ZIP 放在仓库根目录，保留原名。先分别用 `Get-FileHash -Algorithm SHA256` 对照 J0，再解到不同的空目录并在各目录执行 `sha256sum -c SHA256SUMS`。A 包运行 `py -3 -IB check_instance_access.py`，B 包运行 `py -3 -IB replay_desktop_d1.py --list` 和 `py -3 -IB replay_desktop_d1.py --case j1-two-clicks --channel instance`。当前环境使用仓库虚拟环境的 Python。列出命令只核对索引。

```powershell
uv sync --locked
$msys = 'C:\msys64\msys2_shell.cmd'
$env:DENBAR_NATIVE_NODE = (Get-Command node.exe).Source
.\tools\denbar\develop.ps1 -Action Test -Variant Tests
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance -G Ninja -DCMAKE_BUILD_TYPE=Release -DDENBAR_TEST_PEER=OFF -DDENBAR_LAB_GAME=OFF -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance --parallel 1 && cmake --install cmake-build-instance --component DenbarInstance --prefix cmake-build-instance/r1-stage'
& $msys -defterm -here -no-start -ucrt64 -c 'cmake -S src/denbar/instance -B cmake-build-instance-peer -G Ninja -DCMAKE_BUILD_TYPE=Release -DDENBAR_TEST_PEER=ON -DDENBAR_LAB_GAME=OFF -DFETCHCONTENT_SOURCE_DIR_JSON=$(cygpath -m "$PWD/cmake-build-denbar/_deps/json-src") && cmake --build cmake-build-instance-peer --parallel 1'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/instance_replay.py cmake-build-denbar/tests/test_sunshine.exe'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/instance_access.py cmake-build-instance-peer/denbar-instance-test-peer.exe'
& $msys -defterm -here -no-start -ucrt64 -c './.venv/Scripts/python.exe -B tests/denbar/instance_interop.py cmake-build-instance-peer/denbar-instance-test-peer.exe'
& $msys -defterm -here -no-start -ucrt64 -c 'set -e; for check in j1-evidence service-image direct-desktop service-credentials service installer-image verify-install session-statistics backup-acl recovery-acl single-file; do powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "tests/denbar/$check.Tests.ps1"; done'
uv run --locked lb-update-clang-format
git diff --check
```

普通原生入口没有外部输入时跳过 A 包专用用例，B 包参数化用例仅由回放驱动启用。`instance_replay.py` 每次重新验证两份原包和完整清单，再通过内存管道驱动 `test_sunshine`。`frames()` 只取一组示例并在内存保留前导零。`instance_access.py` 生成临时 mTLS 身份，运行已编译的模拟端，`instance_interop.py` 另测原无能力路径。CMake 的安装步骤只复制到仓内构建目录，不注册服务。

## 回退与真机前置

本轮从 `0154ebad4eb129efb05797ba3575d15dbf8d2616` 开始。结束模拟先停止接单，核对本场最后结果，正常退出并保留隔离账本。无部署变更可回退。后续若真机切换，须先排空并核对原局关窗、撤权、流、输入、入口和档案，证据不足保持隔离。按[桌面交接](j1-handoff.md)核验实际版本、媒体身份和回退清单。

真机 J1 仍需同版 S2/W2/B2、获准的独立实验池、可重置主机、普通合成账号和活动桌面、直达 IPv4、同一 UTC 时源、无旧授权或活动流。仅负责人控制禁派、排队取消核账、恢复资格和 D1 结束停派。`LAB_1080P60` 需在目标机实测 HEVC 1920×1080、60 fps、20000 kbps 后由 Java 登记。盒子实测音画、窗口移动和键盘反馈另取证。
