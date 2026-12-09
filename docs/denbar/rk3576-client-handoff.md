# RK3576 盒子首次自动配对与启动交接

交付给 `denbar-shell` 与实例控制服务的开发者。核对基线为盒子本地 `master` 的 `b4836a6ae45b1ac52c90655a3a24b90d04d49820`。用户可以从“云游戏”或“云桌面”开局。盒子连接获分配的 Windows 实例，自动完成配对，再按用户选择启动或恢复串流。

| 产品入口 | 盒子发送的开局意图 | 首帧验收 |
| --- | --- | --- |
| 云游戏 | 携带选中的平台游戏 ID。实例服务向启动器交付游戏许可，盒子连接登记的“云游戏”媒体应用。平台游戏 ID 与 Moonlight 应用 ID 分别传递。 | 看到本次选中的游戏画面，并能操作。 |
| 云桌面 | 申请交互式 Windows 桌面，连接登记的桌面媒体应用，直接捕获该用户桌面。 | 看到该实例的桌面，键鼠输入生效，桌面开局不会启动游戏进程。 |

**首期先接云桌面。** PC 云电脑页请求 `entryType=desktop` 和应用 ID `7608024`。游戏入口可以显示“暂未开放”。当控制端收到 Windows 的 HTTP 503 和错误码 `game_launcher_unavailable` 时，提示当前节点尚未安装游戏启动器，结束本次游戏尝试。后续将启动器安装到登记位置并开通对应游戏后，再展示游戏开局操作。两个入口分别授权，游戏不可用时由用户自行选择是否重新申请桌面租约。

## 从现有入口修改

| 盒子代码位置（相对仓库根目录） | 当前行为与修改点 |
| --- | --- |
| `src/viewmodel/GameSessionVM.cpp`，`startCloudComputer`、`prepareCloudComputer`、`setPairing` | PC 云电脑入口已把配对成功信号接到 `beginStream`。在这里接入已认证的平台分配结果，向后传递本局的主机和媒体参数。PC 游戏卡和 TV 游戏入口应复用同一实际启动流程。 |
| `src/streaming/StreamTypes.h` 的 `SessionRequest`、`src/streaming/StreamHostConfig.cpp` 的 `resolveStreamHostConfig` | 当前从本地主机配置读取地址、主机 ID 和档位。受管开局要使用平台签发的会话标识、截止时间、分配的媒体地址和端口、主机身份、本局入口角色及对应的媒体应用 ID。默认 HTTP/HTTPS 媒体端口 47989/47984 分别写在 `MoonlightPairing.cpp` 与 `MoonlightSession.cpp` 的端点构造逻辑中；改为共用分配结果和已批准的串流档位。 |
| `src/streaming/moonlight/MoonlightPairing.cpp`，`prepare`（第 51 行起） | 新主机的四位 PIN 已由系统随机源生成并补齐前导零，随后立即调用 `m_host.pair`。在这两步之间等待控制端确认窗口已打开。复用现有 `m_epoch` 隔离重复点击、取消、切换主机和迟到的回调。 |
| `src/streaming/moonlight/MoonlightHostClient.cpp`，`pair`、`pairChallenge`、`launchOrResume` | 已实现原生挑战、签名校验、最终 TLS 确认及应用发现。受管会话使用租约的显式应用 ID。当前空 ID 会匹配英文 `Desktop`，与本镜像的两个中文入口都不匹配。对强制加密的托管镜像，还应校验返回的 `sessionUrl0` 为分配范围内的 `rtspenc` 端点。 |
| `src/streaming/StreamingController.cpp`、`src/streaming/StreamingRelaunch.cpp` | 网络重试和应用重启后的短期恢复记录都要比对当前租约标识、代次和截止时间，再核对主机、应用与证书。旧快照跨局时丢弃。 |
| `src/streaming/moonlight/PairingStore.cpp`、`src/main.cpp` 的 `stream/identityDir` | 保留盒子自己的客户端证书、私钥和 `clientId`，按稳定 `hostId` 固定主机证书。保持已有私有文件权限。本局在 Windows 上登记的 `clientUuid` 由实例控制服务保存。 |
| `qml/pc/PcCloudPage.qml` 第 329 行起、`GameSessionVM::pairingStage` | 受管流程显示“正在分配主机／正在安全配对／正在连接”及可执行的错误提示。PIN 在内存中传递，受管模式不向 QML、日志、异常、遥测或持久化配置输出。保留用户取消操作。 |

当前接入点是 PC 形态的云电脑页。`qml/pc/PcShellContent.qml` 的游戏卡启动回调和 `qml/tv/TvMain.qml` 的演示会话还需要接到同一个平台开局入口。工具 `tools/streaming/pairing-tool.cpp` 适合独立调试；正式交付应修改产品入口。[盒子源码](https://cursor.com/codebase/denbar/denbar-shell/tree/master)

## 一次开局的调用顺序

1. **平台分配。** 盒子用已认证的设备和用户会话申请所选入口。控制端为该设备分配独占租约，返回 `sessionId`、截止时间、`hostId`、媒体端点、本局唯一的 `entryType`、对应应用 ID 和主机身份校验材料。盒子只连接获分配的主机。当前盒子源码中尚未接通这段配对控制接口，以下消息是双方待实现的契约，具体 URL 和鉴权机制由平台项目确定。
2. **盒子上报本次 PIN。** 在 `MoonlightPairing::prepare` 中生成一次四位字符串，通过已认证的加密控制连接提交 `sessionId`、本次尝试标识及 `pin`。开窗重试保持同一尝试标识，以便控制端对账。控制端核对设备、租约和有效期，确定 **Windows 媒体主机实际看到的盒子源 IP**；NAT 后可能多盒共址，仍须逐盒校验凭据和本次 PIN。
3. **实例控制服务开窗。** `denbar-instance` 在 Windows 本机校验管理 TLS 证书指纹，使用本机管理凭据获取 `GET /api/csrf-token`，再用 Basic、`X-CSRF-Token` 和 `Content-Type: application/json` 调用 `POST /api/denbar/pairing-window`。提交 `sessionId`、`address`、`pin`、`ttlSeconds` 和租约授权的 `entryType`。云游戏使用 `game`，云桌面使用 `desktop`；省略该字段按旧调用处理为 `game`，有效期为 1–120 秒并受租约截止约束。收到 HTTP 201 后，控制端向原盒子确认本次尝试可以开始。若开窗响应丢失，先按同一会话查询和对账；HTTP 409 时检查已有窗口、待配对请求和信任记录。管理凭据、CSRF 和 47990 管理连接均留在主机。
4. **原生握手。** 盒子收到匹配当前会话与 `m_epoch` 的确认，才调用 `m_host.pair(endpoint, samePin, epoch)`。使用同一个 PIN，保留现有原生挑战、证书签名和最终 TLS 验证。在接受新主机证书时核对平台登记的媒体证书指纹。将受管等待时间限制到本次窗口和租约截止；当前手工流程的 300 秒请求超时和 360 秒总超时会跨过窗口。取消后终止请求、清理 PIN 并通知控制端关闭本次窗口。
5. **两端确认后启动。** 实例服务查询 `GET /api/denbar/pairing-window?sessionId=<id>`，核对返回的 `entryType` 与本局授权一致，仅在 `paired` 时绑定返回的 `clientUuid` 并确认本局放行。盒子在本端 TLS 成功且收到本局放行后，沿 `ready → beginStream → launchOrResume` 继续。读取已认证的 `/serverinfo`、`/applist`，检查目录只有本局授权的一项：游戏为“云游戏”（`1811640719`），桌面为“云桌面”（`7608024`）。主机空闲时 `/launch`，同局同应用已运行时 `/resume`，遇到被占用的其他应用则停止。保持现有输入和媒体管线，通过 `StreamingController::framePresented` 记录盒子首次实际呈现的时间。
6. **重连与收局。** 同一租约、同一入口、同一主机指纹、双向证书仍有效时直接走认证连接。收局时控制端关闭窗口，使用 `POST /api/clients/unpair` 按本局 UUID 撤权并核对信任清单。盒子里的主机证书只说明“认得这台主机”。下一局若主机已撤销盒子证书，由新租约授权重新配对，保留原有主机指纹用于比较；现有 `pair` 会拒绝已有固定证书，需要为这个方向的重新登记增加分支。遇到主机证书变化时，等平台确认换证。直接调用 `repairPairing()` 会忘记本地信任，不能作为自动恢复手段。

其中，盒子 GameStream 查询中的 `uniqueid` 是本地稳定客户端 ID，`uuid` 是每次请求的随机值。Windows 返回的 `clientUuid` 标识获准证书，`sessionId` 标识租约；控制端应分别记录。关闭窗口只结束该次握手授权，已获信任的证书需要按 UUID 单独撤销。[Windows 接口说明](windows-service.md#rk3576-免网页配对)

## 验收

| 场景 | 可观察的通过条件 |
| --- | --- |
| 新盒子首次开局 | 用含前导零的 PIN；Windows 开窗成功后盒子才发 `getservercert`。两端认证成功，信任列表只新增一个 UUID，分别以游戏和桌面租约验证，盒子用正确的应用 ID 启动，并从所选入口呈现第一帧，全程无需打开主机网页。 |
| 跨入口请求 | 游戏证书只列出游戏，桌面证书只列出桌面。主动提交另一入口的应用 ID 或试图恢复另一入口时，Windows 主机拒绝。切换入口需交回旧租约，结束旧媒体应用，确认撤权后再建新局。 |
| 同局断线 | 复用原证书、UUID 和存量游戏，发出 `/resume`；游戏进程不重复启动。 |
| 桌面优先部署 | 在没有 `denbar-launcher.exe` 的主机上完成桌面首次配对和画面验证，游戏开窗应返回 HTTP 503 且不创建信任。随后安装真正的启动器，再用新游戏租约验证可用性。 |
| 错 PIN、已过期、同时两盒或迟到确认 | 不满足授权的尝试不能建立新信任或触发启动；取消或换机后到达的旧确认无效。 |
| 收局并换盒 | 撤权后旧盒子再次认证失败；新租约只绑定新盒子的 UUID。相同盒子再获新租约时能在保留主机指纹的情况下重新登记。 |
| 主机证书变更或错误应用 | 指纹不符、目录与登记 ID 不符、其他应用占用时停止，并向用户显示可理解的失败原因。 |

盒子端可扩展 `tests/tst_MoonlightPairing.cpp`、`tst_MoonlightHostClient.cpp`、`tst_CloudStreamFlow.cpp` 和 `tst_StreamingReconnect.cpp`，在各阶段注入确认、拒绝、超时和取消。最后用实际 RK3576 和 Windows 实例验证选游戏到首帧、音频、输入及撤权重连。
