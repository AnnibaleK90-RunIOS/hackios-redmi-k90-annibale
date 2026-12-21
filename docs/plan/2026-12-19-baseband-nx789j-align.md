# 按 NX789J 方式落地 K90 基带栈（实施指南）

2026-12-19，适用 REDMI K90（`annibale`，SM8750，iOS 26.6.2 `23G90`）。NX789J 的基带方案是“内核虚拟 Apple PCIe 基带 + 原生 CommCenter/BBUpdater + QMUX↔QRTR 桥 + IPA v5.5 数据面 + 用户态补丁库”。K90 已在这条路上走到 5G 注册、VoNR 通话、短信与 IPA 收发可用的阶段，但仍有双卡/停机恢复等缺口。本文给执行 Agent 一份对照 NX 的分层契约、需要落地或补齐的清单、完成判据与雷区，避免从头重做已完成项。

## 1. 目标与来源

目标：让 K90 的实体 MPSS（SM8750，modem.mdt）与 IPA v5.5 按 NX 的架构暴露给原生 iOS 电话栈，且保持 K90 自己的固件、射频校准、EFS 与双卡数据不被破坏。NX 方案的定位是“方案 C”：原生 `CommCenter` + 内核虚拟 `AppleBasebandPCI`/MHI 通道 + QMUX↔QRTR 协议桥 + 内核/用户态适配服务。

执行前先读 NX 基带材料，它们是本指南的事实源：

- [m0_commcenter_re.md](https://github.com/GIT-LINCC/nx789j-hakios-ios26/blob/main/docs/baseband/m0_commcenter_re.md)：CommCenter/Mav25 握手、Apple 私有 QMI 服务、TLV 清洗、UIM 预配、PDP 数据面契约。
- [m5_m6_m7_sms_volte_readiness.md](https://github.com/GIT-LINCC/nx789j-hakios-ios26/blob/main/docs/baseband/m5_m6_m7_sms_volte_readiness.md)：M5–M7 就绪度与 P0 清单。
- [ipa_v55_cleanroom_spec.md](https://github.com/GIT-LINCC/nx789j-hakios-ios26/blob/main/docs/baseband/ipa_v55_cleanroom_spec.md)：IPA/GSI 寄存器、QMAP、QMI IPA、SMMU。
- `wave6–wave9` 逆向报告与 `docs/baseband_upstream_notes.md`。

本地可读路径 `/tmp/hakios-nx`，提交 `2399474bf91ca7bde0b535b628e609440dfd3cf6`。

| NX789J 文件 | 职责 | K90 对应位置与现状 |
|---|---|---|
| `patches/xnu-12377/added/bsd/dev/hakios_nx789j_modem.c` | PAS 4 / 0x26 流式加载 modem.mdt + modem_dtb、SMP2P/IPCC client 2、GLINK IPCRTR、QRTR 路由、受限 SSR | `xnu/files/bsd/dev/annibale/annibale_modem.c` 与 `annibale_modem_*.inc`、`annibale_ipa_mdt.inc`，已用同一 PAS 路线并支持 RMTFS/SSR |
| `patches/xnu-12377/added/bsd/dev/hakios_ipa_v55.c` | IPA v5.5/GSI v5.5 MMIO、SMMU SID `0x4a0/0x4a2`、QMAP、QMI IPA（svc 49）、pdp_ip0..3 | `annibale_ipa.c` 与 `annibale_ipa_*.inc`、`annibale_ipa_data.inc`，已打通数据、DAD 通知与 Skywalk 委托 |
| `patches/xnu-12377/added/iokit/Kernel/HakiosBaseband.cpp` | 虚拟 IOKit 服务：`AppleBaseband`、`AppleBasebandPCIControl(bootstage)`、18 个 `AppleBasebandPCIInterface`、`AppleBasebandPCIMAVPDPManager`、21 选择子 `AppleIPAppender`、事件通知 | `xnu/files/iokit/Kernel/AnnibaleBaseband.cpp` 与 `AnnibaleBaseband*.inc`，服务集合与通道表同源 |
| `patches/xnu-12377/added/bsd/dev/hakios_bb_qmux.c` | QMUX↔QRTR 转换、共享端口、CTL 本地应答、Apple 私有服务分级拦截、出站 TLV 清洗、UIM `0x006e→0x0038`、DSDS 隔离 | `xnu/files/bsd/dev/annibale/annibale_bb_qmux.h` 与 `annibale_bb_*.h`，已有共享端口、私有服务、NAS `0x33` 清洗、BSP 激活应答 |
| `userland/inject_bb26.c`、`scripts/userland/mk_commcenter_bb.py` | 23G90 CommCenter 补丁库（Fake Boot、媒体栈、SMS 回退、能力位）与两处 postponement 指令补丁 | `userland/src/inject/inject_bb.c`、`userland/mkcommcenter.py`，已实现 4 项能力位 + AP 媒体栈 + postponement `b -0x30` |

## 2. NX 基带栈分层

请求路径固定为：`CommCenter`/`BBUpdater` 打开 `AppleBasebandPCI` 系列 IOKit 服务与 QMUX 通道 → 内核桥（`HakiosBaseband`/`AnnibaleBaseband` + QMUX 桥）把 QMUX 帧转成 QMI over QRTR → GLINK IPCRTR 送达 MPSS 的 QMI 服务 → 响应按原路返回；数据面由 WDS 会话启动 `pdp_ipN`，经 IPA/GSI 与 QMAP 收发包。

### 2.1 Layer 0，MPSS 与传输

NX 的 `hakios_nx789j_modem.c` 用 TrustZone PAS 4（modem）与 0x26（modem_dtb）按 256 KiB 分块流式加载 `modem.mdt`/`modem_dtb`，投票 RPMh/时钟，经 AOP 与 SMP2P（共 428 项，含 `ipa-smp2p-in`）和 IPCC 与 MPSS 握手，再经 GLink + QRTR 提供 QMI。K90 的 `annibale_modem.c` 等价但更多：TFTP 读写、RMTFS、`persist` ext4、QTEELS/RPMB、受限 SSR（IPA 活动时只下电基带留离线，避免整机 HARD_RESET）。这部分**保持 K90 实现**，只核对接口语义。

完成判据：MPSS 从 PBL/AMSS 正常启动，QRTR 能发现 DMS/UIM/NAS/WMS 等服务；`kern.annibale.bb_sahara` 报 `nas_reg=1` 且 `mpss_stops=0`；SSR 后本次开机内可恢复（除已知 IPA 活动限制）。

### 2.2 Layer 1，IOKit 虚拟服务与 ABP 通道

NX 的 `HakiosBaseband.cpp` 发布的拓扑：`AppleBaseband` → `AppleBasebandPCIControl` → 每通道一个 `AppleBasebandPCIInterface` → `AppleBasebandPCIMAVPDPManager` 与 `AppleIPAppender`。

- `AppleBasebandPCIControl`：属性 `bootstage` 是 32 位 SInt32，0=PBL、1=SBL、2=AMSS；变更时发 IOGeneralInterest 通知 `0xe3ff8100`，接口节点发 `0xe3ff8101`，载荷 24 字节 `{abpErrorType, pad, arg1, arg2}`。
- `AppleBasebandPCIInterface`：匹配属性 `ABPInterfaceProtocol`，通道表来自 `libPCITransport`：`pbl(0)`、`sahara(1)`、`diag(2)`、`refs(3)`、`qmux1(4)`、`qmux2(5)`、`rom(6)`、`boot(7)`、`ari(8)`、`trace(9)`、`at(10)`、`dpl(11)`、`mediactl(12)`、`vcom(13)`、`gnss(14)`、`qdss(15)`、`virtual_timesync(17)`、`boot_logger(20)`。
- `AppleIPAppender`：21 个 selector。
- `AppleBasebandPCIControlUserClient`：4 个 selector（open/close/readLogs/loggerTune）。
- `AppleBasebandPCIUserClient`：13 个 selector（open/close/write/read/sendImage/readRegister/abortChannelAsync/startChannelAsync/mapMemory/mapMemoryWithClientData/unmapMemory/registerTimeEvent/deregisterTimeEvent；以 K90 的 `annibale_bb_board.h` 枚举为准）。

异步 selector（startChannelAsync 等）必须用 `sendAsyncResult64(ref, result, NULL, 0)` 完成，`count=0`。

启动握手（见 [m0_commcenter_re.md](https://github.com/GIT-LINCC/nx789j-hakios-ios26/blob/main/docs/baseband/m0_commcenter_re.md) Q1）：`BBUpdater` Stage 1 通过 `pbl` 通道 `sendImage` 下发 loader；Stage 2 先对 `sahara` 通道做 `open(0)` + 两次 `startChannelAsync(0/1)`，随后调用 `BBUUpdateSource::prepareRemoteData()` 校验 FDR/APTicket，失败即 `close` 退出（`iola` 根因）。Sahara Hello 的 `mode=0/1` 会跳过 Maverick `0x100` 校验。

若改 23G90 用户态，`capabilities::abs::shouldBoot()` 返回 0 会走原生的 `"#I Faking bootup"`/`"Wait for Ready on Fake Boot"`，直接等 `bootstage=2` 后起 QMI；23G90 的 `shouldBoot` 硬编码返回 1，需在 `libTelephonyCapabilities.dylib` 的缓存字节做进程内改写（NX 的 `inject_bb26.c` 用 7 指令序言校验 + `__cxa_guard` 解码，或对 CommCenter 副本做 1 条指令补丁）。K90 当前走的是完整虚拟握手路线（内核 Sahara 应答 + `mkbbfw.py` 造未签名 IM4M），不依赖 Fake Boot，这是允许的替代路线，但两者只选其一并记录。

完成判据：服务发布顺序满足 `AppleBasebandPCI` → `AppleBasebandPCIControl(bootstage)` → 通道节点 → PDP 管理器与 `AppleIPAppender`；`CommCenter` 能看到正确的 `bootstage` 与通道协议；`BBUpdater` 或 Fake Boot 路径能进入 AMSS 阶段。

### 2.3 Layer 2，QMUX↔QRTR 协议桥

QMUX 帧：`byte0=1` I/F type，`bytes1-2` 长度（小端，从 byte1 数到结尾），`byte3` 控制标志（主机 `0x00`，modem `0x80`），`byte4` 服务类型，`byte5` client id，其后是 QMI SDU。CTL（服务 0）的 SDU 头是 `flags(1)、txn(1)、msg(2)、tlvlen(2)`；其他服务是 `flags(1)、txn(2)、msg(2)、tlvlen(2)`。一个 QMUX 客户端对应一个 QRTR 端口；QRTR 的 `DEL_CLIENT` 让服务端释放客户端状态。

NX 桥的规则（`hakios_bb_qmux.c`，K90 的 `annibale_bb_qmux.h` 已实现大部分，逐项核对）：

- **共享端口**：NAS 最多接受 10 个 QRTR 客户端，CommCenter 会开约 19 个，因此同一服务的多个客户端共享一个 QRTR 端口；桥上把客户端 txn 换成自己的 txn 发出去，响应按映射还原并只发给对应客户端；指示广播给该服务全部已打开客户端（各自 cid）；客户端全部关闭或 MPSS 重启时关端口。`keep_indications` 防止一个客户端关闭指示把别人的也关掉。
- **CTL 本地应答**：GetClientId、ReleaseClientId、RevokeClientId（指示）、SetDataFormat、Sync、SetPowerSaveMode、ConfigPowerSaveMode(Ext) 全部本地成功，不发给 MPSS。
- **Apple 私有服务分级**：23G90 枚举 `0xe1–0xed` 与 `0x52 MS`。NX 做法：`BSP(0xe2)` 的初始化（`0xb001` 芯片信息、`0xb00c` ActivationRegister 及已激活/已预配/SIM 锁接受指示）本地应答；`AUDIO(0xe1)` 本地应答或转接，`0x0038 NotifyIpVersion` 必须回成功否则 `AVCRTPStackController` 当作 `RTPManager::stackError`；`CIQ/AWD/VINYL/ELQM/P2P/APPS/SFT/MAVL1` 一律回 `QMI_ERR_NOT_SUPPORTED`，绝不透传给 MPSS。K90 已实现 BSP 与 AUDIO `0x0038`、其余 unsupported 计数，需核对私有服务范围是否覆盖 `0xeb–0xed`（K90 当前判定是 `0xe1..0xea`）。
- **私有消息与 TLV 出站清洗**：标准服务上的苹果私有 Msg ID（`NAS 0x1002/0x1004/0x1007/0x1008/0x00e6/0x00eb`、`0x5550–0x557c`、`WDS 0x5561/0x5562` 等）与 `>=0x80` 的 TLV 必须拦截或剥离。NX `should_strip_outbound_tlv()` 的表：`VOICE 0x0020` 去 `0x60/0x61`（受 `voice_dial_tlv_strip` 控制）；`NAS` 去 `0xA0–0xA4、0xA6、0xAF、0xB0、0xB2、0xC0、0xD1、0xE0`；`WDS` 去 `0x90、0x91、0x9B、0x9C、0xA1、0xA2、0xAA、0xAE、0xAF、0xBD、0xC1、0xC2、0xD0、0xD1、0xDD`。K90 已有 NAS `0x33` 清洗：只带 Apple TLV 的在本机按请求结果成功应答，混合的剥掉 `0xa0+` 后转发，去空后本地应答。注意这是把 NX 的 `0x33` 规则推广到同族请求，照此补齐其余服务。
- **UIM 预配**：23G90 CommCenter 从不发标准 `UIM_CHANGE_PROVISIONING_SESSION (0x0038)` 或 `UIM_SWITCH_SLOT (0x0046)`，只发 `UIM_MAP_PROVISIONING_SESSION_TO_SLOT (0x006e)`。桥上把 `0x006e` 记录后转成标准 `0x0038` 推卡到 READY（K90 已定义 `BBQ_UIM_CHANGE_PROVISIONING_SESSION` 常量）。
- **WMS 与 VOICE**：23G90 `WMS 0x05` 全部 20 个外发请求与 TLV 都是标准 QMI，0 个 Apple 私有，直接透传；`VOICE 0x09` 除 `0x0020` 的 `0x60/0x61` 外均为标准；呼叫相关还有通过 `NAS 0x03` 发出的 `0x00a1`、`0x00e2`、`0x5562`（`0x5562` 需在 NAS 下拦，不是 VOICE）。
- **QOS/WDA/WDS 端点心**：`WDS 0x00a2` BindMuxDataPort 与 `QOS 0x002b` BindDataPort 需要补 `0x10` TLV（端点 4:1），`WDA 0x0020` SetDataFormat 补 `0x17`、`0x0030` SetCapability 补 `0x01`（K90 已给 QOS 补过 TLV）。

完成判据：`test-annibale-bb-bridge.py` 及变异测试通过；真机上 CommCenter 的 NAS 客户端在共享端口上 `in flight 0, dropped 0`，无私有扩展触发的 `QMI_ERR_MALFORMED_MSG`；UIM 能从 DETECTED 到 READY。

### 2.4 Layer 3，IPA v5.5 数据面

NX 的 `hakios_ipa_v55.c` 直接操作 IPA v5.5 / GSI v5.5：SM8750 上的 `ipa-reg = 0x03F40000`、`gsi = 0x03E04000`、`ipa-shared = 0x03F50000`，PAS 15（`ipa_fws`）固件，`apps-smmu` 的 SID `0x4a0`（AP）与 `0x4a2`（uC），GSI 中断 SPI 432，WAN 端点 `AP_MODEM_TX`/`AP_MODEM_RX`，QMI IPA（svc 49）4 条消息，QMAP v1/v4/v5 封装与 WDA/WDS 绑定。完整寄存器表见 [ipa_v55_cleanroom_spec](https://github.com/GIT-LINCC/nx789j-hakios-ios26/blob/main/docs/baseband/ipa_v55_cleanroom_spec.md)。要点：

- 访问任何 IPA/GSI 寄存器前必须确保核心时钟 `IP0` 与 CNOC 路径 `CN0` 已投票拉起；对未解码地址的试探写会触发 SError/Data Abort。
- SMP2P 的 `ipa-clock-query`（Bit 0）是 MPSS 运行期随时可翻转的信号；收到后要在时钟与总线投票持锁时先清 valid 或写 `ipa-clock-enabled` 并置 valid，再发 IPCC 门铃；M4 阶段保持 IPA 时钟常开最稳妥。
- 数据接口 `pdp_ip0..3` 对应 mux 1..4，`IFT_CELLULAR`、零字节 L2、`IFF_POINTOPOINT`/`UP`/`RUNNING`；K90 已用原生 `IFNET_FAMILY_CELLULAR` 并接入 Skywalk 委托。
- 桥要发 Apple 私有 `WDS 0x5561`（TLV 0x01：16 字节 IPv6 + 前缀长度）DAD 通知，否则 CommCenter 10 秒 `kDADMissing` 拆链。
- IPA 5.5 的 `GSI` 通道停止是已知缺口：IPA 活动期间做 MPSS SSR 前必须用 `gsi_halt_channel_ee` 干净停机，否则可能触发 HARD_RESET。K90 当前以“保留离线”规避，完整 SSR 待补。

完成判据：`pdp_ip0..3` 出现且路由正确；双向抓包与对端可核对；WDS Start 得到有效句柄与运行参数；关闭数据后会话与接口清理干净；IPA 活动时 SSR 不触发整机复位。

### 2.5 Layer 4，用户态补丁与配置

NX 的 `inject_bb26.c` 与 `mk_commcenter_bb.py` 做了以下事，全部可按需移植或已在 K90 实现：

- **Fake Boot**：把 `capabilities::abs::shouldBoot()` 缓存字节置 0（或对 CommCenter 副本 1 条指令改），跳过 PBL/Sahara/`prepareRemoteData`；对应的 `bootstage=2` 由内核先行发布。K90 走完整握手，不需要此项，但可用来缩短启动或排障。
- **复位保护**：`shouldPanicOnBasebandReset()` 置 0，可选 `shouldBlockResets()=1`。
- **IMS 语音走 AP 媒体栈**：拦截 `CFPropertyListCreateWithData/Stream` 与 `dictAfterMergingPlistsAtPath`，在 `IMSConfig` 上设 `Media.VoiceOnAP.EnableAPOnlyMode=true`、`Internal.UseAPMediaStack=true`、`Internal.AllowRTPStackHandover=false`，并 interpose `sd::IMSSubscriberConfigInterface::shouldUseAPMediaStack` 返回 `isCS ? false : true`；把 `RTPManager::m_controllers[Baseband]` 或等价路径重定向到 `AVCRTPStackController`，避免 QMI `MS 0x52`。这样 VoLTE/VoNR 的 RTP 走 `pdp_ip` 的 UDP，不依赖基带 RTP 卸载。
- **AP RTP 不走 Skywalk**：设置 `FEATUREFLAGS_DISABLED=ipTelephony/PSVoiceOnApUseSkywalk` 并 interpose `_os_feature_enabled_impl`，让 `AVCAudioSession` 走 BSD socket 回退。K90 当前已在 IMS 上算出 AP RTP 与 `pdp_ip1/rd0` 路径，需核对是否同样受 Skywalk 开关影响。
- **短信回退**：把 `IMSConfig.SMS.TransportFallback` 强制为 true，IMS SIP MESSAGE 失败时可回落 NAS WMS `0x0020`。
- **能力位对齐**：`getPacketFilteringVersion` 3→0（避免不支持的 WDS 休眠过滤请求）、`supportsSimultaneousNRStandaloneInDualSIMMode` 1→0、`supportedPDPContextCount` 10→4（对齐 4 个 `pdp_ip`）、`supportsEmergencyQMIExtensions` 1→0（走标准 NAS 0x007A）。
- **CommCenter postponement 两处改写**：23G90 文件偏移 `0x8c444` 与 `0x8f4d0`，原指令 `cbz w0,+0x10 (0x34000080)`，改为 `b -0x30 (0x17fffff4)` 落到 `mov w0,#0; b epilogue` 块；NX 另有把前置 `tbz`（`0x8c410`/`0x8f49c`）改成 `nop` 的变体。两处都要先校验 20 字节模式恰好命中 2 处、原指令与目标块字节一致、sha256/UUID/identifier 固定，再原地重算 CodeDirectory 页哈希并 ad-hoc 重签。K90 的 `userland/mkcommcenter.py` 已按此实现。
- **基带音频陷阱**：`BasebandVoice.driver` 若发布成功却拿不到硬件时间戳，`GroupErrorTimer` 会触发 `AudioSession_ResetModem` 复位基带；未启用 CS 语音前不要让 `BVCanPublishBasebandVoice` 返回 YES，或用 AP 媒体栈绕开。
- **服务 plist**：NX 指出 23G90 若裁掉 `com.apple.telephonyutilities.callservicesd.plist`（34 个 MachServices）则拨号/来电瘫痪，裁掉 `com.apple.identityservicesd.plist` 则 `imagent`/`MobileSMS` 异常；另需 `com.apple.CommCenterMobileHelper/RootHelper` 与 `com.apple.nehelper-embedded`。K90 打包时要核对这几项是否在位。

K90 已实现并通过真机验证的：`inject_bb.c` 的 4 项能力位 + AP 媒体栈 + `shouldUseAPMediaStack` + SMS 回退、`mkcommcenter.py` 两处改写、`libannibale-bb.dylib` 加载、`bb_sim_activation=1`、默认 `modem_no_wds=0`、IPA 与 VoNR 接通（5G SA 通话 4 秒、SIP 200 OK）、短信收发、QOS 0x002b 端点 TLV、`AUDIO 0xe1/0x0038` 成功、`WDS 0x5561` DAD 指示。需要补齐或继续观察的：IPA 活动期间的完整 MPSS SSR（`gsi_halt_channel_ee`）、DSDS 双卡的 UIM 映射与默认数据卡切换、运行中卡刷新后的恢复、语音优先时的制式切换稳定性。

完成判据：真机连续多轮开机都能注册（5G 与 LTE 均覆盖）、IMS 注册为 Voice+Sms、VoNR/VoLTE 呼叫接通并正常挂断、短信往返成功、双卡场景按用户设置切换数据卡、无 MPSS 断言与无整机复位。

## 3. 实施步骤

1. **确认基线参数与现场**。核对默认启动参数 `modem=3 bb=1 ipa_data=1 modem_no_wds=0 bb_sim_activation=1 modem_nas_usage=2`、`BB_INJECT=1`、`BB_PATCH_COMM_CENTER=1` 与当前镜像一致；保留 K90 自己的固件目录、射频校准与 EFS，不复制 NX 的 `modem.mdt` 或任何身份数据。完成判据：列出本轮要动的文件与回归项，设备操作保持串行。
2. **匿名化后的协议桥对表**。对照 NX `m0` 的私有服务表、TLV 清洗表、UIM 转换与 K90 的 `annibale_bb_qmux.h`/`AnnibaleBaseband.cpp`/`AnnibaleBasebandPolicy.inc`，逐项标注“已实现 / 需补 / 不适用”。补 `0xeb–0xed` 私有服务判定、`VOICE 0x0020` 的 `0x60/0x61` 剥离开关、NAS `0x5562` 归类、WDS `0x90+` 清洗是否齐全。完成判据：宿主 `test-annibale-bb-bridge.py --mutations` 与新增用例通过。
3. **补齐 IPA 完整 SSR 路径**。实现 `gsi_halt_channel_ee` 及 IPA 停机的有序状态机，确认时钟/总线投票释放顺序、SMMU 映射拆除与 QRTR 端口重建；保留现有“IPA 活动时只下电基带留离线”作为保底。完成判据：宿主回放与真机各覆盖一次 IPA 活动期间的 SSR，整机不复位、本次开机内恢复注册与数据。
4. **补齐 DSDS 与卡生命周期**。核对 `0x006e`→`0x0038` 的订阅隔离、NAS 请求按卡 1/卡 2 复用或分端口、卡刷新指示后的重新预配、默认数据卡切换；核对 `bbq_keep_indications` 不会把一卡的指示关到另一卡上。完成判据：双卡开机稳定注册，切换数据卡后数据与 IMS 按目标卡工作，卡刷新后自动恢复。
5. **用户态补丁的剩余能力位与 plist**。把 NX 列出的能力位逐项核对 K90 是否已覆盖（缺少的按 `inject_bb.c` 现有 `bb_land_one` 机制实现，带符号/序言校验，不写死地址），补齐 CallServices/identityservices/CommCenter helper plist。完成判据：宿主 `inject_bb_host_test` 与真机拨号、短信、来电场景全部正常。
6. **收尾验收**。按第 4 节验证矩阵跑完宿主与真机，记录每轮镜像哈希、默认参数、注册制式、IMS 状态、IPA 收发包计数、是否出现 MPSS 断言/SSR/HARD_RESET。

## 4. 验证与工具

宿主回归（K90 已有）：`tools/tests/test-annibale-bb-bridge.py`（含 `--mutations`）、`test-annibale-modem-loader.py`、`test-annibale-modem-voice-wms.py`、`test-annibale-qtee.py`、`test-ufs-handback.py`、`test-annibale-bb-mux.py`、`tools/bootargs.py --check`、`tools/check-docs.py`；NX 侧可参考 `scripts/kernel/test_mpss_*` 与 `scripts/userland/test_mk_commcenter_bb_host.py`、`verify_bb_userland_live.py`。

真机判据与状态读取：`kern.annibale.bb_sahara`（`nas_reg`、`nas_radio`、`answered_here`、`mpss_stops`、`dms_sets`、`qtee_pfm_err`）与 `kern.annibale.modem_state`、`pdp_ip0..3` 收发计数、`ipsec2/ipsec3` ESP 计数、`CommCenter` 的 `ImsRegistrationState`、出现 `QMI_QOS_GLOBAL_QOS_FLOW_IND` 与 `SIP 200 OK`。启动参数：`bb_radio_diag=1` 开诊断、`bb_sim_activation=1` 发 23G90 激活结果、`modem_no_wds`、`ipa_data`、`bb_wds_selftest=1` 只记录请求不写档案。不要公开真实 ICCID/IMSI/IMEI 或原始个人日志。

## 5. 雷区与禁则

- **不要改动 K90 的固件与身份数据**。`modem.mdt`、`modem_dtb`、`persist`、efs/RPMB 里是这块板子的校准与身份；NX 的 modem 镜像、EFS 表或 `modemr.jsn` 不能替换进来。
- **不要整段照抄 NX 硬件常量**。IPA/GSI 寄存器偏移来自 SM8750，但时钟、GPIO、SMMU SID 路由与射频前端是板级配置，以 K90 自己设备树和 `annibale_*` 代码为准；NX 的 `ipa_v55_cleanroom_spec` 用于核对寄存器语义，不是替代 K90 的 bring-up 代码。
- **不要在 IPA 仍活动时粗暴复位 MPSS 或重走 PAS**。先安全停 GSI/IPA 并拆除映射，再 SSR；否则可能走 `HARD_RESET`。当前保底策略是保留离线，不要为“寄存器上看起来成功”而跳过安全检查。
- **不要把未验证的私有消息透传给 MPSS**。`0x55xx`、`>=0x80` TLV 与 Apple 私有服务是 SM8750 原厂 MPSS 不认识的东西，会返回 `MALFORMED_MSG`/`INVALID_ARG` 甚至卡死共享 NAS 端口；出站清洗与本地应答必须先过，且 `0x33` 类只带 Apple TLV 的请求要本地化处理。
- **不要期望 CommCenter 会发送标准 UIM 预配命令**。23G90 只发 `0x006e`，必须由桥转 `0x0038`，否则卡片停在 DETECTED，注册或语音都受影响。
- **不要让 `BasebandVoice.driver` 在无硬件时间戳时发布**。会触发 `AudioSession_ResetModem`；改用 AP 媒体栈并让 `BVCanPublishBasebandVoice` 返回 NO 或提供占位 I2S。
- **不要对 CommCenter 做无校验改写**。两处 postponement 的 20 字节模式与目标块字节、哈希、UUID 都必须先验后改，原地重算 CodeDirectory 页哈希并保留全部 entitlements；改完 ad-hoc 重签、走可信路径加载，不改只读系统卷。
- **不要用伪造返回值掩盖能力缺失**。只对 NX 明确验证过“返回 0/成功可让原生代码走兼容分支”的能力位做设置（如 PDP 数量、包过滤版本、双 SA、紧急扩展）；其它能力缺失应按反汇编补底层契约。
- **启动参数与权限**。`BB_INJECT=1` 与 `BB_PATCH_COMM_CENTER=1` 是打包器开关，真机调试前确认对应副本与 TrustCache/签名一致；每轮只保留一个内核与一个用户态载荷，避免混入旧镜像。
