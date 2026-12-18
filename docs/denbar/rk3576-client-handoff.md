# RK3576 盒子首次自动配对与启动交接

本页保留早期联调基线。盒子 `32c18f7` 的 PC 云桌面只使用 [J1 桌面交接](j1-handoff.md)，不得套用历史地址、身份或游戏入口。

交付给 `denbar-shell` 与实例控制服务的开发者。核对基线为盒子本地 `master` 的 `b4836a6ae45b1ac52c90655a3a24b90d04d49820`。用户可以从“云游戏”或“云桌面”开局。盒子连接获分配的 Windows 实例，自动完成配对，再按用户选择启动或恢复串流。

| 产品入口 | 盒子发送的开局意图 | 首帧验收 |
| --- | --- | --- |
| 云游戏 | 携带选中的平台游戏 ID。实例服务向启动器交付游戏许可，盒子连接登记的“云游戏”媒体应用。平台游戏 ID 与 Moonlight 应用 ID 分别传递。 | 看到本次选中的游戏画面，并能操作。 |
| 云桌面 | 申请交互式 Windows 桌面，连接登记的桌面媒体应用，直接捕获该用户桌面。 | 看到该实例的桌面，键鼠输入生效，桌面开局不会启动游戏进程。 |

**首期先接云桌面。** PC 云电脑页请求 `entryType=desktop` 和应用 ID `7608024`。游戏入口可以显示“暂未开放”。当控制端收到 Windows 的 HTTP 503 和错误码 `game_launcher_unavailable` 时，提示当前节点尚未安装游戏启动器，结束本次游戏尝试。后续将启动器安装到登记位置并开通对应游戏后，再展示游戏开局操作。两个入口分别授权，游戏不可用时由用户自行选择是否重新申请桌面租约。

## 云桌面联调进度（2026-12-10）

盒子本地 `master` 在上述提交之上已有未提交的受管客户端实现，包括 `src/streaming/StreamSessionControl.cpp` 和 `docs/streaming/cloud-desktop-control.md`。盒子项目 12 月 9 日记录了本地编译和模拟控制端测试通过，当时控制服务尚未上线。现场应分别核对 RK3576 正在运行的构建和平台实际收到的请求。

1. **先查租约请求。** 点击云桌面后，盒子使用已登录会话向 `stream/controlBaseUrl`（或 `DENBAR_STREAM_CONTROL_URL`）指定的 HTTPS 控制服务发送 `POST /stream-sessions`，请求 `entryType=desktop`。控制服务返回分配主机、媒体证书指纹、桌面应用 ID 和串流档位。当前受管入口缺少控制地址会提示“云桌面服务不可用”。如果现场转到手工 PIN 流程，先核对运行中的盒子程序、产品入口及其控制地址。
2. **沿同一次开局核对配对。** 盒子在 `POST /stream-sessions/{sessionId}/pairing-attempts` 提交本次尝试；实例在 Windows 本机开窗成功后返回 `window_open`。原生握手完成且查询结果为 `authorized` 后，盒子才可以启动桌面。盒子访问不到 Windows 的 47990 符合部署设计。明文 47989 的 `/serverinfo` 总是返回 `PairStatus=0`。判断旧客户端证书授权要查看携带该证书与 `uniqueid` 的 HTTPS 查询，特别是 GameStream XML 的 `status_code="401"`。
3. **补齐失信后的同局重连。** 当前盒子已支持在新桌面租约中保留相同的主机指纹、自动重新登记。已有租约重连时，如果认证请求返回客户端未获授权，当前代码仍走失败路径。应由控制服务先确认该设备仍持有未过期的原租约，并核对主机媒体证书指纹。证书有效时复用现有连接授权；证书被拒时，控制端按本局 UUID 和窗口状态对账、清理本局残留并确认主机可以开窗，再允许一次自动重新登记。到期或撤销的租约结束，主机指纹变化时停止。遇到其他租约、应用或未知配对占用时保留现场，避免重试影响别的用户。

### 盒子提示“主机暂时无法处理请求（503）”

12 月 10 日，盒子用原客户端证书和已保存的主机指纹读取 5070 实例的 HTTPS `/applist`。主机指纹一致，HTTP 返回 200，GameStream XML 返回 `status_code=503` 和 `status_message="Managed application entry unavailable"`，应用列表为空。该请求已通过客户端证书认证，在获取应用目录时失败。

Windows 实例运行 `89abc612`，已启用 `require_registered_app`。`GET /api/apps` 显示“云桌面”直接捕获桌面，“云游戏”指向 `denbar-launcher.exe`。`GET /api/clients/list` 中的 RK3576 记录均缺少 `entryType`。在这个双入口目录下，主机会为这些旧证书选择游戏角色。当游戏启动器不可用时，主机返回上述 XML 503。失败后主机诊断为 `stage=ready`，`runId` 为空。

- **盒子和控制服务。** 盒子点击“云桌面”时申请桌面租约。控制服务在 Windows 本机开窗时显式传入 `entryType=desktop`，并核对配对完成后返回的角色和 `clientUuid`。盒子应同时检查 HTTP 和 GameStream XML 状态。诊断只记录不带查询串的请求路径、XML 状态码及已知的错误原因。
- **旧记录迁移。** `POST /api/clients/update` 只能按 UUID 启停信任。当前构建要求受管开窗时信任列表为空，即使旧记录已禁用也会返回 HTTP 409。先核对控制服务已能签发租约、主机已排空，并逐条确认允许撤销的 UUID。同名记录的归属不明时保留现场，可先用信任列表为空的独立实例联调。受管迁移成功后，盒子应沿用已核对的主机指纹。
- **真机验收。** 首次桌面租约完成后，盒子用自己的证书读取 `/applist`，应获得 XML 200，且唯一应用为“云桌面”（`7608024`）。主机空闲时启动该应用，以盒子显示 Windows 桌面且键鼠可操作作为首连通过条件。随后在同一有效租约内断线重连，验证能恢复会话。

## 双机直连交接：已配对盒子与全新盒子

联调目标是让 `192.168.3.148` 上的 RK3576 直接显示 `192.168.2.104` 上的 5070 桌面。GameStream 的桌面发现、启动、恢复和音视频传输可以在两端完成。现场已验证盒子持有主机认可的客户端证书，下一步先给这张证书授予桌面权限，再验证实际首帧。

**Windows 端。** 新安装包提供 `tools\denbar\direct-desktop.ps1`。现有盒子按指纹执行 `Grant`；对全新盒子，再用 `-CertificatePath` 导入它的公开 PEM。Windows 检查 PEM 的 DER SHA-256 与独立核对的指纹一致。仅能同时授权一个直连客户端，授权持续到管理员撤销。Windows 的 `HostIdentity -HostCertificatePath` 可导出主机的公开证书和指纹，供全新盒子固定目标主机。详见 [Windows 升级和授权操作](windows-service.md)。盒子仅连接媒体端口，本机管理接口由 Windows 管理员使用。

**给 denbar-shell 的开发提示词**

> 请给 RK3576 的“云桌面 → 开始”增加显式启用、默认关闭的双机直连模式。沿用 `StreamEntry::Desktop`，单独传递开局方式；当前 `GameSessionVM` 和 `MoonlightPairing::prepare` 都会把云桌面转到平台租约路径，两处都要接入直连方式。为直连配置稳定的 hostId、5070 地址 192.168.2.104、桌面 ID 7608024、2560×1440@60 和强制加密。云游戏保留原入口。受管开局失败时沿用原错误处理。
>
> 已配对盒子复用原客户端身份和已固定的主机 PEM。全新盒子在本机调用 `PairingStore::ensureIdentity` 生成身份，提供导出客户端公开 PEM 和显示其 DER SHA-256 的方式；私钥始终保存在盒子。管理员在 Windows 上用这两项完成授权。盒子从可信部署渠道接收 Windows 导出的主机公开 PEM 和已核对的主机指纹，校验 DER SHA-256 后按 hostId 调用 `PairingStore::saveServerCertificate`。已有主机证书不匹配时提示主机身份变化并停止。客户端证书指纹标识盒子；主机证书指纹标识 5070。
>
> 登记就绪后，用户点击一次“开始”即使用客户端证书和私钥建立固定主机证书的 TLS 连接。直连模式无需调用 `/pair`、申请窗口、生成 PIN 或弹出 PIN 页面。使用认证的 `/serverinfo?uniqueid=...` 确认 `PairStatus=1`，检查 `/applist` 的 XML 状态为 200 且唯一应用为“云桌面”（7608024）；把显式 ID 传入现有 `beginStream → launchOrResume`。空闲主机走 `/launch`，同一个桌面仍运行时走 `/resume`，按所给主机的 `rtspenc` 地址连接。遇到证书拒绝、目录不符或 XML 503 时显示原因并结束本次尝试。直连会话的断线、超时及应用重启恢复也要保留开局方式，重新核对证书、主机和应用。

**盒子侧导出。** 在运行客户端的 Linux 用户下执行。若覆盖过 `stream/identityDir`，将第一行换成正在使用的目录。对新身份，先让客户端在独立空目录生成密钥，再对该目录执行相同命令。只交付输出的公开 PEM，并通过可信渠道核对显示的指纹。

```sh
identity_dir="${XDG_DATA_HOME:-$HOME/.local/share}/denbar/streaming/pairing"
python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["certificatePem"], end="")' \
  "$identity_dir/identity.json" > "$HOME/rk3576-client-public.pem"
openssl x509 -in "$HOME/rk3576-client-public.pem" -noout -fingerprint -sha256 | cut -d= -f2 | tr -d ':'
```

**两台真机验收。** 每次只授权一个测试身份。记录所用身份的公开指纹、各请求的 XML 状态、首个 `framePresented` 事件和操作结果。

1. 用现有身份点击“开始”，确认盒子显示 Windows 桌面，键鼠可操作。断开串流并保留主机桌面会话，再次点击“开始”，确认恢复桌面、再次出现首帧，全程没有 PIN 提示。
2. 撤销旧身份的直连授权，确认它无法列出或启动云桌面。结束之前的桌面会话，使 5070 处于空闲。保留旧身份目录。
3. 切换至独立的新身份目录，从空的主机信任开始。完成上述双方公开证书登记后，仅点击一次“开始”。确认使用这个新指纹的 TLS 请求成功、唯一桌面应用可启动、盒子显示首帧且键鼠可操作；再次断开、重连，确认新身份同样免 PIN。保留真实首帧与重连结果，供两端对账。

## 原始基线的入口与修改点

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

1. **平台分配。** 盒子用已认证的设备和用户会话申请所选入口。控制端为该设备分配独占租约，返回 `sessionId`、截止时间、`hostId`、媒体端点、本局唯一的 `entryType`、对应应用 ID 和主机身份校验材料。盒子只连接获分配的主机。盒子工作区的请求路径、响应字段和鉴权约定见该项目的 `docs/streaming/cloud-desktop-control.md`，控制端应按契约联调。
2. **盒子上报本次 PIN。** 在 `MoonlightPairing::prepare` 中生成一次四位字符串，通过已认证的加密控制连接提交 `sessionId`、本次尝试标识及 `pin`。开窗重试保持同一尝试标识，以便控制端对账。控制端核对设备、租约和有效期，确定 **Windows 媒体主机实际看到的盒子源 IP**；NAT 后可能多盒共址，仍须逐盒校验凭据和本次 PIN。
3. **实例控制服务开窗。** `denbar-instance` 在 Windows 本机校验管理 TLS 证书指纹，使用本机管理凭据获取 `GET /api/csrf-token`，再用 Basic、`X-CSRF-Token` 和 `Content-Type: application/json` 调用 `POST /api/denbar/pairing-window`。提交 `sessionId`、`address`、`pin`、`ttlSeconds` 和租约授权的 `entryType`。云游戏使用 `game`，云桌面使用 `desktop`；省略该字段按旧调用处理为 `game`，有效期为 1–120 秒并受租约截止约束。收到 HTTP 201 后，控制端向原盒子确认本次尝试可以开始。若开窗响应丢失，先按同一会话查询和对账；HTTP 409 时检查已有窗口、待配对请求和信任记录。管理凭据、CSRF 和 47990 管理连接均留在主机。
4. **原生握手。** 盒子收到匹配当前会话与 `m_epoch` 的确认，才调用 `m_host.pair(endpoint, samePin, epoch)`。使用同一个 PIN，保留现有原生挑战、证书签名和最终 TLS 验证。在接受新主机证书时核对平台登记的媒体证书指纹。将受管等待时间限制到本次窗口和租约截止；当前手工流程的 300 秒请求超时和 360 秒总超时会跨过窗口。取消后终止请求、清理 PIN 并通知控制端关闭本次窗口。
5. **两端确认后启动。** 实例服务查询 `GET /api/denbar/pairing-window?sessionId=<id>`，核对返回的 `entryType` 与本局授权一致，仅在 `paired` 时绑定返回的 `clientUuid` 并确认本局放行。盒子在本端 TLS 成功且收到本局放行后，沿 `ready → beginStream → launchOrResume` 继续。读取已认证的 `/serverinfo`、`/applist`，检查目录只有本局授权的一项：游戏为“云游戏”（`1811640719`），桌面为“云桌面”（`7608024`）。主机空闲时 `/launch`，同局同应用已运行时 `/resume`，遇到被占用的其他应用则停止。保持现有输入和媒体管线，通过 `StreamingController::framePresented` 记录盒子首次实际呈现的时间。
6. **重连与收局。** 同一租约、同一入口、同一主机指纹、双向证书仍有效时直接走认证连接。收局时控制端关闭窗口，使用 `POST /api/clients/unpair` 按本局 UUID 撤权并核对信任清单。盒子里的主机证书只说明“认得这台主机”。下一局若主机已撤销盒子证书，由新租约授权重新配对。盒子工作区的 `reregisterMatchingTrust` 分支会保留原有主机指纹进行比较。遇到主机证书变化时，等平台确认换证。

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
