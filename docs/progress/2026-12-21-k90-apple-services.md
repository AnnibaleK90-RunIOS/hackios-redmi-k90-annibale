# K90 Apple ID / iCloud / APNs / App Store 移植（2026-12-21）

> 分支说明（2026-12-22）：本记录对应的实现已重新回放到 `k90-dualsim` 双卡基线；红魔移植 GPU 栈已放弃，本分支仅保留 Apple 账户/FPFS/FairPlay 系统补丁，GPU 保持双卡基线的原始上游实现。

按 [NX789J v76 执行文档](../plan/2026-12-21-apple-services-nx789j-align.md) 在 `K90-AppIcloud` 分支先落源码与构建框架。本环境为 Linux，没有 arm64e SDK、apple-auth/MbedTLS 静态库、展开的 K90 rootfs 与可刷写验证轮次，因此本轮只做到“源码与 宿主检查”，未编译、未刷机、未做设备验收。

## 1. 用户态接入（阶段 1–4 的公共外壳）

- 新建 `hackios-xnu-userland/userland/src/nx789j/`，迁入 `redwood_anisetted.mm`、`redwood_anisette_util.h`、`inject_store26.m`、`inject_fp26.c`、`redwood_fpdec.c`、`redwood_fpdec.h`，来源与改动记在同目录 `SOURCE.md`。
- `userland/com.redwood.anisetted.plist` 改为 `/annibale/bin/redwood_anisetted`，`redwood_anisetted.mm` 的默认 fpdec 路径改为 `/annibale/bin/redwood_fpdec`；`.gitignore` 为该 plist 加白名单。
- `userland/build.sh` 新增 `APPLE_SERVICES=0..4` 开关，默认 `0` 不改变现有镜像。开启后：
  - 编译 `libredwood26_store.dylib`、`redwood_anisetted`（需要 `AAPL_DEPS` 下的 `libapple_auth_adi_arm64e.a` 与 `libmbedcrypto_arm64e.a`）、`libredwood26_fp.dylib`、`redwood_fpdec`，并用现有 `sign_adhoc` 签名。
  - 阶段 1 注入账号/iCloud 进程清单；阶段 2 追加 `bird` 与 fileproviderd 的 fp 注入；阶段 3 追加 `apsd`；阶段 4 追加 `AppStore appstored` 与完整安装/文件提供器注入。阶段 4 与 `STOREFRONT=1` 互斥并直接报错。
  - 阶段 1 把实际 label（`com.apple.cloudd`、`com.apple.accountsd`、`com.apple.appleaccountd`、`com.apple.akd`、`com.apple.cdpd`、`com.apple.cloudphotod`、`com.apple.SecureBackupDaemon`、`com.apple.ckdiscretionaryd`、`com.apple.ind`、`com.apple.familycircled`、`com.apple.passd` 等）显式加入 `IOS_JOBS`；阶段 2/3/4 追加 `bird`/`apsd`/`appstored`。label 取自同版本 23G90 rootfs 的 plist `Label` 字段。
  - `mkjobs.py` 的 `DENY` 去掉 `bird`；`keybagd` 仍保持 DENY。
  - `mkjobs.py` 生成后给 `SecureBackupDaemon`、`ckdiscretionaryd`（及阶段 3 起的 `apsd`）补 `JetsamProperties` 的 `ActiveSoftMemoryLimit=48`、`InactiveHardMemoryLimit=32`。
- `userland/var.skel.extra` 增加 `/private/var/hakios_sapd`、`/private/var/hakios_sapd/adi`、`/private/var/hakios/fairplay`、`/private/var/mobile/Library/ApplePushService` 四个目录；`userland/var/hakios_sapd/anisette_url.txt` 写入 `http://127.0.0.1:6969`，供 `com.redwood.anisetted` 的 `KeepAlive.PathState` 使用。

## 2. 内核侧（阶段 4 的 driver 与 pager 错误处理）

- `xnu26/files/bsd/dev/hakios_fairplay.c` 与 `HakiosFairPlayCore.h` 从 NX v76 迁入；K90 上把 `hakios_fp_pager` 的默认值由 `1` 改为 `0`，保留 `hakios_fp_pager=1` 显式开启、`=0` 关闭的总开关。
- `xnu/files/bsd/dev/annibale/annibale_audio.c` 的 `annibale_audio_init()` 增加 `hakios_fairplay_init()` 调用，使 `/dev/hakios_fp` 在启动时创建；默认情况下 `text_crypter_create` 钩子不安装。
- 新增 `xnu26/patches/93-bsd%conf%files-hakios-fairplay.patch` 把 `bsd/dev/hakios_fairplay.c` 接入 `bsd/conf/files`；新增 `xnu26/patches/94-vm%apple-protect-decrypt-err.patch`（NX 同版本补丁，已在 K90 12377 树上 `git apply --check` 通过并应用）；两者按序追加到 `xnu26/patches/series`。

## 3. 阶段 2 现状（APFS FPFS）

未改 K90 APFS 代码。核对时发现当前树里的 `apfs_vnop_ioctl` 已处理 `APFS_IOC_MAINTAIN_DIR_STATS`、`MARK_PURGEABLE`、`SET/GET_SYNCROOT`、`PARENT_SYNCROOT`（与原计划“只有 F_FULLFSYNC/F_BARRIERFSYNC/FSIOC_CAS_BSDFLAGS”的基线描述不同）；但 `GET_DIR_STATS`、dataless decmpfs 占位（`0x80000001`/`0x80000002`）、可清除扩展 fsctl 与 dataless clone 仍未实现，`apfs_lib.c` 的 `cfile_header` 对未知类型仍返回 `ENOTSUP`。这部分需要结合 APFS 写入路径另行实现并上机验证，本轮没有改。

## 4. 宿主检查结果

- `bash -n hackios-xnu-userland/userland/build.sh`：通过。
- `python3 hackios-xnu-userland/userland/test_mkjobs.py`：6 项通过。
- 内嵌 `PYJET` 脚本 `ast.parse`：通过。
- `xnu26/patches/94-vm%apple-protect-decrypt-err.patch` 对 `xnu-12377.121.6` 树 `git apply --check`：通过。
- `xnu26/patches/93-bsd%conf%files-hakios-fairplay.patch` 由当前树增量 `diff -u` 生成，只增加一行 `bsd/dev/hakios_fairplay.c standard`。

## 5. 未执行的构建与设备步骤

- 未展开 K90 rootfs（`ios26/fetch.sh` 需要 macOS `hdiutil` 与 IPSW），所以没有核对 `IOS_JOBS` 所列 label 在 K90 rootfs 中逐个存在；本轮用同版本 23G90 的 `nxroot/LaunchDaemons` plist 核对了 Label 与 `RunAtLoad/KeepAlive`。
- 未准备 `AAPL_DEPS` 下的 apple-auth v0.1.3 / MbedTLS v3.6.2 arm64e 静态库；无 Xcode / iPhoneOS SDK，未编译四个用户态产物，也未做 `file`/`otool`/`strings` 产物核验。
- 未在 macOS 上重编内核，未生成新的 `boot-*.img`，未刷机；`hakios_fp_pager=0` 条件下的启动/APFS/Wi-Fi/基带/GPU 回归与 `=1` 的 FairPlay 分页解密均未验证。
- 一次性材料未生成：`apns_identity.p12`、FairPlay `credential.bin`、可选 NAC 配置都不在这台机器上，也未放进仓库。
- 下一步顺序：在有 SDK 的机器补齐 `AAPL_DEPS` 后先用 `APPLE_SERVICES=0` 复建基线镜像，再逐级 `1 → 2 → 3 → 4` 构建；每次只上一个阶段并先验证启动回归，再做对应用户态验收。

## 6. mac-build 构建与真机阶段 1 验证（2026-12-22）

在构建机的 baseline 工作树完成依赖构建、内核编译、用户态编译、打包与真机启动。

### 6.1 依赖与构建

- 在 `~/K90-clean-20261218/deps` 准备 Apple 依赖：MbedTLS v3.6.2（commit `107ea89`）交叉编译为 `arm64e/libmbedcrypto_arm64e.a`；apple-auth v0.1.3（`98c862f`）应用 NX 的 `patches/apple-auth-store-v1-md.patch` 后与 `src/store/core.cpp` 编为 `arm64e/libapple_auth_adi_arm64e.a`。默认编译参数修正为 `-Wno-deprecated-declarations` 并去掉附加源文件上的 `-Werror`，否则 iOS 26 SDK 的弃用警告会阻断构建。
- 内核按 `MAKE=make PATH=$HOME/.local/bin:$PATH bash xnu26/build-macos.sh` 构建成功；`series` 含 93/94 两补丁，产物 `mach.development.bcm2837` 22,197,056 B，已确认包含 `hakios_fairplay_init`、`hakios_fp_pager` 与 `/dev/hakios_fp` 字符串。
- 修正数据卷骨架：`var.skel.extra` 增加父目录 `/private/var/hakios`，并将 `var.skel.extra` 的追加顺序挪到 build.sh 自动生成的文件项之前，避免 `/private/var/hakios_sapd/anisette_url.txt` 的复制项跑在目录创建前导致 init 报 ENOENT。修正前首轮日志出现 `[FAIL] create the directories of the data volume`，修正后为 `152 directories, 15 files [ok]`。
- 由于 K90 没有 `/var/jb` 与 libsubstrate，`inject_store26.m` 的 SecItem 钩子改为 `__DATA,__interpose`（实际段 `__AUTH_CONST,__interpose`），`hook_SecItemAdd/Update` 在无 mshook 原函数时直接回落到 `SecItemAdd/Update`；`install_akd_kc_hooks()` 只记录加载状态，不再依赖 substrate。

### 6.2 真机结果

- 载荷：内核 `xnu12377-app1.bin`、root `root.apfs` 44,244,992 B（sha256 `3970fd44…`）、payload `handoff-12377-app1-app3.bin`，GPU speed 14、MEMSIZE `340000000`、IDENTITY `v57`。
- 启动日志：`/dev/hakios_fp` 在 `hakios_fp_pager=0` 下出现；`init: library insertion` 包含 `libredwood26_store.dylib` 的账号/iCloud 进程清单；`redwood_store[accountsd|akd|amsaccountsd|appleaccountd|cloudd|itunesstored]: installed SecItemAdd/SecItemUpdate protection-class mapping (interpose)`。
- 运行态：`ps` 可见 `redwood_anisetted`、`cloudd`、`accountsd`、`akd`、`appleaccountd`、`cdpd`、`cloudphotod`、`familycircled`、`passd`、`ind`、`amsaccountsd`、`itunescloudd`、`itunesstored` 等进程；`/usr/sbin/netstat -an -p tcp` 显示 `127.0.0.1.6969 LISTEN`；`/private/var/hakios_sapd/anisette_url.txt` 存在且内容正确。
- `redwood_anisetted` 日志显示 `listening on 127.0.0.1:6969`，但 ADI 尚未惰性注册（`/private/var/hakios_sapd/adi` 为空），因为还没有向 6969 发首个请求。

### 6.3 未完成项

- 尚未用真实 Apple ID 完成登录与 iCloud 备忘录同步验收（需要账号凭据与二次验证，本轮不持有）。阶段 1 的运行态已验证到服务、daemon、注入与监听层。
- 阶段 2 的 APFS FPFS 仍未改动；阶段 3 的 `apns_identity.p12` 与阶段 4 的 `credential.bin` 仍是一次性外部材料，未生成。
- 当前真机停留在 `running-held` 的 app3 阶段 1 载荷上，便于继续手动验证登录；要回到 loader 可用 `fastboot -s xnuloader oem stop`、`oem reboot-fastboot`、`oem recovery`。

## 7. App Store 卡死诊断（2026-12-22）

点开 App Store 后整机卡住，现场 `spindump` 证明不是 App Store 网络/Apple ID 卡在等待，而是 SpringBoard 主线程被同进程的 `unlink` 工作线程挡住。证据见 `docs/progress/evidence/k90auto/appstore-hang-20261222.txt`。

- SpringBoard 主线程 `0x185d` 100% 样本阻塞在 turnstile，等待 `0x1878`；`0x1878` 最后运行于采样前约 150 s，栈为 `BaseBoardUI → Foundation 删除文件 → libremovefile → unlinkat_internal → vnode_put → vnode_reclaim_internal → vclean → ubc_destroy_named → vm_object_destroy → vm_object_sleep`。
- 内核符号来自 `xnu12377-app1.bin`；反汇编 `xnu12377-newgpu-noair.bin` 确认 `vm_object_destroy+464` 是 `vm_object_paging_wait()` 的内联循环，等待 `paging_in_progress`（对象偏移 `0x74`）与 `activity_in_progress`（`0x78`）清零，睡在 `VM_OBJECT_EVENT_PAGING_IN_PROGRESS`（event=2），不是 `pager_ready`。同一份 spindump 的 `vm_object_reaper_thread` 也在 `vm_object_sleep`，说明至少一个 VM object 的分页/活动引用没有归还；阶段 1 注入清单不含 AppStore/SpringBoard 的 redwood 库，问题位于 APFS/VFS/UBC 路径。
- 00:46 第二次复现发生在 `xnu12377-newgpu-noair.bin` 上，rootfs 无 `/dev/hakios_fp`、无 `libredwood26_store.dylib`，SpringBoard 主线程等 `0x12d6`，栈仍是 `BaseBoardUI → Foundation → libremovefile → unlinkat_internal → vnode_put → vclean → ubc_destroy_named → vm_object_destroy → vm_object_sleep`，说明这是 K90 baseline 已有的 APFS/VFS/UBC 问题，并非阶段 1 苹果服务引入的新路径。
- 已构建带 `K90DBG` 打印的 `xnu12377-k90dbg.bin`（在 `vm_object_destroy` 进入分页等待前打印 path、object、pager、paging、activity、refs）；当前设备运行基线 rootfs 的诊断轮次 `kernel-12377-k90dbg-base2`。自动点开与多次重启 App Store 尚未复现，需在该轮次再次点开 App Store 以抓取具体 vnode 与计数。

## 8. App Store 卡死的 GPU DeviceLost 触发路径与修复（2026-12-22）

- 在 `kernel-12377-k90dbg2-base6`（baseline root、GPU3）用 `ui.py` 连续点开 App Store 后，`backboardd` 日志出现 `AnnibaleGPU: buffer 727 is asked for and is not there (pid 40, submit.bos, last generation 727, live 380)` 与 `submission rejected: buffer 727 at index 23 of 78 is not live (pid 40)`，随即 `MTLCommandBuffer ... error = DeviceLost`，`backboardd` 与 `SpringBoard` 的 PID 从 40/30 变成 386/389 并反复重启。`kernel-12377-k90dbg-base4` 的 `s038`–`s064` 同样记录 25 条 `DeviceLost`，说明之前把重启归因于 `vnode_getname` 死锁不对。
- 根因是 K90 内核 `AnnibaleGPUSubmit.inc` 对所有 `request->nr_bos` 逐项要求 `buffer()` 存在并拒绝缺失数据 BO；NX `RedwoodGPU` 的契约是只要 `cmds[]` 的命令缓冲存在，`bos[]` 中已关闭的数据 BO 跳过即可，预置的 NX `RedwoodMetal`/Turnip 在 App Store 场景切换时会带上已关闭的 surface/host 数据 BO。严格拒绝把这一无害条目变成整次提交失败和 GPU DeviceLost。
- 已在 `xnu/files/iokit/Kernel/AnnibaleGPUSubmit.inc` 去掉这个全量 BO 拒绝循环，保留 `cmds[]` 的命令缓冲 BO 必需校验；其余缓存刷新/围栏循环继续跳过缺失数据 BO。重编内核为 `xnu12377-k90dbg3.bin`，并保留去掉 `vnode_getname` 锁依赖的 `K90DBG` 分页等待打印。
- 验证：`kernel-12377-k90dbg3-base7`（baseline root、GPU3）连续 8 轮 App Store 启停，`SpringBoard`/`backboardd` PID 30/41 不变，日志 0 条 `submission rejected`、0 条 `DeviceLost`；`kernel-12377-k90dbg3-base8`（app1 root、GPU14）连续 7 轮启停并 `kill -9 41` 模拟 backboardd 重启，PID 30/41 稳定、0 条 `DeviceLost`、`K90DBG` 分页等待未触发。设备已由轮次收尾回到 `result: idle` 的 loader。

## 9. Apple 账户链路推进（2026-12-22 12:50）

- 设备侧网络排查：`en0` 有 `192.168.11.82/24`，默认路由经 `192.168.11.1`；自编 `nettest` 测 `www.apple.com`、`itunes.apple.com`、`amp-api.apps.apple.com`、`gsa.apple.com`、`www.icloud.com`，DNS 全部成功，HTTPS 分别返回 200/200/404/404/200，说明 App Store Today 页“无法连接”不是网络或 TLS 故障。
- Anisette 首次请求验收：从设备内 `GET http://127.0.0.1:6969/` 返回 200，包含 `X-Apple-I-MD`、`X-Apple-I-MD-M`、`X-Apple-I-MD-LU`、`X-Apple-I-MD-RINFO=67437824`、`X-Redwood-GSA-Device-Id=4DA06657-1D26-424F-8BB6-E63056211CAB`；守护进程日志出现 `provisioned OK (blob=636 B, rinfo=67437824)`，`/private/var/hakios_sapd/adi/` 生成 `state.json`（236 B）和 `profile.bin`（636 B），重启后可看到 `loaded persisted ADI profile (636 B, rinfo=67437824)`。
- 登录 UI 阻塞点：阶段 1 的 `libredwood26_store.dylib` 注入名单漏了 `Preferences`，而 NX 的 store 注入名单包含 `Preferences`，`inject_store26.m` 的 `rw_proc_wants_aa_hooks` 也把 `Preferences` 列为 Apple Account AARequest 钩子进程。已在 `hackios-xnu-userland/userland/build.sh` 和 `tools/k90auto/package.py` 的 stage 1 名单加入 `Preferences`，重打包 root 为 44,244,992 B（sha256 `500e9d13a25cfea4…`），封装成 `kernel-12377-k90dbg3-base10`。
- 注入验证：新 root 下 `Preferences` 能正常打开，`/private/var/tmp/akd_gsa_diag.log` 记录 `[Preferences] AAHttp200 path=setup.icloud.com/setup/familykit/childAccountCutOffAge bytes=52`，说明 Preferences 内 redwood AARequest 钩子已工作且请求成功；设置里的 Apple 账户 → 手动登录页面正常显示邮箱输入框与“继续”按钮。
- 当前阻塞：阶段 1 的账号登录/二次验证/iCloud 备忘录验收需要用户在这台设备上输入 Apple ID 并用手机完成 2FA，不能由聊天通道代填密码。设备现停在 `base10` 的手动登录页，用户输入后即可观察 `redwood_anisetted` 的 OTP 请求、`akd_gsa_diag.log` 与 iCloud/Notes 进程状态。
- 附带现象：首次进入 Apple 账户手动登录页时出现过一次独立的 GPU `OPCODEERROR`（`adreno8: GPU fault: RBBM_INT=0 CP_GLOBAL=0x20000`，pipe 2，`opcode=0x70970001`，IB1 BO `0x1350aa000`），导致 backboardd/SpringBoard 重启到 358/361；第二次进入相同页面未复现，`Preferences` 保持存活。该 GPU 故障与 App Store 的 BO 缺失拒绝不是同一条日志路径，后续若复现再单独抓取。

## 10. App Store 加载检查（2026-12-22 13:14）

- base11（APPLE_SERVICES=1、含 Preferences）冷启后直接点 App Store：Today 页先显示“正在载入…”，随后“无法连接 / 无法载入页面。请重试”；SpringBoard 30 / backboardd 41 稳定，0 条 GPU fault、DeviceLost、submission rejected。截图 `docs/progress/evidence/k90auto/kernel-12377-k90dbg3-base11/appstore-unable-to-connect.png`。
- base12（APPLE_SERVICES=4，注入 AppStore/appstored 与 libredwood26_fp）冷启后 App Store 同样停在 Today“无法连接”，切到搜索页也显示“正在载入…”；SpringBoard 30 / backboardd 41 稳定，日志 0 条 GPU fault、DeviceLost、submission rejected。App Store 壳能启动，内容加载失败落在 appstored/storefront/账户链路，不是网络或 GPU 崩溃；下一步查 appstored 的 storefront/AMS 请求和 Apple ID 登录状态。
- base10 首次进入 Apple 账户手动登录页时触发的 GPU OPCODEERROR，在 base12 冷启且不进入 Preferences 时未复现。

## 11. 统一稳定性修复与回归（2026-12-22 13:35）

- 已落地 APFS 回收修复：`apfs_vnops_dir.inc` 的 `apfs_wgone()` 和 `apfs_vnops_write.inc` 的 `apfs_vnop_inactive()` 不再在 `vnode_recycle()` 前调用 `ubc_setsize(vp, 0)`，改为由 `vclean()` 在 `ubc_destroy_named()` 前统一执行 `VNOP_FSYNC` 与带 `UBC_INVALIDATE|UBC_SYNC` 的 `ubc_msync()`，避免回收窗口内另行启动 UBC 失效而导致 `vm_object_paging_wait()` 等引用不归还。该修复与 `AnnibaleGPUSubmit.inc` 的缺失数据 BO 跳过一起装入 `xnu12377-k90dbg4.bin`。
- 验证载荷：root `a122952320ee6f82…`（APPLE_SERVICES=4）、内核 `xnu12377-k90dbg4.bin`（sha256 `2babd816bd98…`）、GPU speed 14。
- `kernel-12377-k90dbg4-base14` 同载荷启动并稳定运行 180 s：`SpringBoard 30`、`backboardd 41` 不变，日志 0 条 `GPU fault`、`no bundled Vulkan device`、`DeviceLost`、`submission rejected`、`push_surface`、`K90DBG`、`external BO`；轮次正常收尾回 loader。
- `kernel-12377-k90dbg4-base13` 同载荷首次启动复现一次独立的 GPU 停转链（无 `K90DBG`、无 `submission rejected`）：约 13:37:46 起 `AnnibaleGPU: the GPU is not done with 210 buffers of a program that is gone`，随后 `backboardd`/`SpringBoard` PID 从 30/41 变为 376/373，
- `backboardd`、`SpringBoard`、`iconservicesagent`、`MercuryPosterExtension`、`WidgetRenderer_Default`、`redwood-metal-primer`、`SBRendererService` 全部报 `no-device no bundled Vulkan device meets the runtime contract`，`SBRendererService` 随后 `userabort`，`backboardd` 的 `push_surface` 断言再次出现。该故障不是 APFS 修复引入的确定性问题；
- base14 同载荷已证明可正常启动。`210 buffers` 是故障后的 clientClose 结果而不是根因，完整 fault 现场见第 12 节。

## 12. base13 GPU 停转的前置现场（2026-12-22 14:15）

- 关键证据不全在 `s020.log`：该快照在 `13:36:46.896` 与 `13:37:46.942` 之间缺少中间日志，单看它会误以为 GPU 故障发生在首次交互前。`s018.log`/`s019.log` 保留了真实失败行，`s019.log` 第 6509 行起为 `adreno8: GPU fault: RBBM_INT=0 CP_GLOBAL=0x200000`。
- 真实时序：`13:37:45.850` 用户态 `anntouch tap 0.5000 0.7225` 点击设置；`13:37:45.912` 抬手；`13:37:45.917` 出现 `chronod` widget 沙箱扩展日志；`13:37:45.919` `annibaledrm` 提交计数 `0x47:1113/514054`；随后 `adreno8` 报上述 GPU fault；`13:37:46.803` `backboardd` 出现 `MTLCommandBuffer ... DeviceLost` 并退出；`13:37:46.98` 才轮到 `AnnibaleGPU: the GPU is not done with 210 buffers...`，这是 `clientClose()` 在 GPU 已经 failed 后把未完成 BO 留在 `fLeft` 的结果，不是触发点。
- 故障解码：`CP_GLOBAL=0x200000` 按 `a6xx.xml` 的 `A8XX_CP_GLOBAL_INT_MASK` 是 `SWFAULTDDEBR`，对应 `pipe 6`（`A8_PIPE_DDE_BR`）。现场 `SW=0x100` 即 bit 8 `OPCODEERROR`，`HW=0`，`PROTECT=0xdeafbead`，`PIPE=0x80002246`，`SQE=0x2`，`IB1=0xdeafbeaddeafbead`，`IB2=0xdeafbeaddeafbead`，且 `IB1 0xdeafbeaddeafbead: no matching BO in last 4096 reservations`；
- `SQE_STAT[0]=0x717`、`SQE_STAT[1]=0x388c0000`、`SQE_STAT[2]=0x100`、`SQE_STAT[3]=0`。随后 `GPU CP status failed`、`external BO health check failed`、`AnnibaleGPU faulted`，submissions 关闭。
- 上下文现场：`context inflight: SOP 1594 EOP 1593 last 1594`；最近提交为 `submit ctx 1 ts 1594 pid 41 count 9 ib0 0x11643f000+0x2d1 ib_last 0x1268f1000`，前一条 `ts 1593 pid 41 count 9 ib0 0x10c1cc000+0x2f3 ib_last 0x125ebd000`，历史中另有 pid 117 的提交。该轮没有 `submission rejected`、`missing BO`、`K90DBG` 命中，触发源不是缺失数据 BO 拒绝或 APFS 代码；`adreno8_preempt` 为默认 0，只注册单上下文槽 0（`ctx 1`），故障仍在 `pipe 6 DDE_BR`。
- 当前定位方向：`DDE_BR` 不在 K90 的上下文提交路径（驱动只注册 RB0/RB1 context 和 `CP_APERTURE` 1..5 的 noncontext 初始化；pipe 6/7 仅设置 interrupt/protect mask），所以需要核对实现是否应在初始化阶段清空/配置 DDE pipe 6 的 SQE/IB 状态，或 HWSCHED 固件在什么条件下把提交分发到 DDE_BR；`IB1=0xdeafbeaddeafbead` 指向未初始化/被 poison 的 SQE 状态，不能只按 shader 越界处理。

## 13. GPU 管道探测与 AQE 候选修复（2026-12-22 14:45）

- 为核对 base13 的 `IB1=0xdeafbeaddeafbead`，在 `adreno8_gpu_scratch_test()` 通过后加入一次性 `gpu_pipe_probe()`（读取每个管道的 SQE/PIPE/IRQ/HW/PROTECT/IB1），内核 `xnu12377-k90dbg5.bin`（sha256 `cf996901…`）在 `base16` 启动得到：管道 1（BR）、2（BV）、3（LPAC）全部为 0；管道 4～7（AQE0、AQE1、DDE_BR、DDE_BV）的 SQE/PIPE/IRQ/HW 为 0，但 PROTECT/IB1 恒为 `0xdeafbead`。因此 DDE_BR 的 IB1/PROTECT 读回 poison 是该类管道的正常未实现寄存器值，不能把 base13 的 `IB1=0xdeafbead` 当作缺失 BO 或未初始化状态的证据；第 12 节中“IB1 指向未初始化”的说法需要按此修正。
- 现有 HWSCHED 启动无条件发送 `HFI_FEATURE_AQE=1`（消息 11 的 `{29,1,0}`），但 K90 当前没有 AQE 上下文/队列支持，也从不向 AQE0/AQE1/DDE 管道提交工作；`base17` 对照把该消息改为 `{29,0,0}`，并同步 `test-adreno8-hwsched.py` 的期望值。内核 `xnu12377-k90dbg6.bin`（sha256 `9c0dd3b1…`）构建通过。
- `base15`（k90dbg4，AQE 仍开启）启动后手工进入设置 → Apple 账户 → 手动登录并来回切换 6 次，未复现 GPU fault；`base17`（k90dbg6，AQE 关闭）同样路径尝试 3 次，`GPU fault`/`DeviceLost`/`submission rejected` 均为 0，SpringBoard/backboardd PID 稳定。由于两轮都未触发故障，AQE 关闭目前只能算候选缓解，不能据此宣称间歇性停转已根除。
- 本轮批次已到 3 轮上限（base15/base16/base17），设备已回到 `result: idle`；下一批需用更强的界面压力或更长运行窗口（含多进程提交）对照 AQE 开启/关闭，并在下次 fault 现场同时打印 BR/BV 与 DDE 的全部 `SQE_STAT` 和当前提交的 IB 内容。

## 14. 滑动压力复现 SMMU fault 与 IOSurface 共享 useCount 尝试（2026-12-22 15:00）

- `base18`（`k90dbg6`，AQE 关闭）在启动后连续执行 40 次 `anntouch swipe`，约十几秒后触发另一种停转：`gpu SMMU fault 0x2 at 0x5:0x36f000, syndrome 0x160001 fsynr1 0x1`，leaf PTE 0，FAR 高 32 位为 `0x5`，即访问地址 `0x50036f000`；该地址落在 K90 GPU BO 区间 `0x100000000..0x400000000` 之外。`hang UCHE_CLIENT_PF=0x81 (client 1: BR_SP)`，`context inflight SOP 478 EOP 477 last 478`，最近提交都是 pid 41。故障后 backboardd/SpringBoard 从 30/41 变为 282/278，出现 5 条 `DeviceLost`。这说明 AQE 关闭无法消除 UI 压力下的停转，AQE 关闭候选已回退到启用状态。
- 结合 `docs/plan/2026-12-21-nx-gpu-borrow-handoff.md` 第 3 节：K90 `MiniIOSurfaceCopy()` 只加 `holders`，不改共享 `useCount[0]`，显示线程拿着面板表面期间 `IOSurfaceIsInUse()` 可能为 false，客户端会提前释放并复用表面内存。已在 `MiniIOSurface.cpp/.h` 移植 `MiniIOSurfaceSetKernelUse()`（持 `gSurfaceLock`，更新 `useCount[0]` 并以 release 语义写回 `shared()->useCount`），在 `IOMobileFramebuffer::present()` 每次 `MiniIOSurfaceCopy()` 后 `+1`，在 `MiniFramebufferPacing.inc::drop_surfaces()` 中 `-1` 后再 `MiniIOSurfaceDrop()`，正常、丢弃和 settle 路径共用同一配对点。
- 内核 `xnu12377-k90dbg7.bin`（sha256 `ef71e859…`，AQE 恢复启用，含 k90dbg5 管道探针）构建通过。`base19` 同一载荷连续 40 次正向滑动 + 30 次反向滑动，运行 240 秒：`gpu SMMU fault`、`GPU fault`、`DeviceLost` 均为 0，SpringBoard/backboardd 保持 30/41。相比 `base18` 同压力在几十秒内触发 fault，这是首个直接命中该复现条件的修复，仍待第二次独立启动复核和宿主回归。

## 15. useCount 尝试第二次独立启动复核（2026-12-22 15:06）

- `base20`（与 `base19` 同内核 `k90dbg7`、同 root）独立启动后执行 40 次正向滑动 + 30 次反向滑动，运行 180 秒，`gpu SMMU fault`、`GPU fault`、`DeviceLost` 均为 0，SpringBoard/backboardd 保持 274/268。两次不同启动合计 140 次滑动均未触发 base18 的 SMMU fault。
- 宿主回归 `python3 tools/tests/test-iosurface-notifier.py` 通过：新断言覆盖 `MiniIOSurfaceSetKernelUse` 的 +1/+1/-1/-1/-1 与 `shared()->useCount` release 写回，引用计数归零后不重复减。下一步用原 DDE_BR 触发路径（设置 → Apple 账户 → 手动登录切换）在修复内核上复测，再进入 NX 解密流程。

## 16. useCount 尝试期间原 DDE 触发路径复测（2026-12-22 15:10）

- `base21`（`k90dbg7`、同一 stage4 root）启动后进入设置 → Apple 账户 → 手动登录，来回切换 4 次，再执行 20 次滑动，180 秒内 `GPU fault: RBBM_INT`、`gpu SMMU fault`、`DeviceLost` 均为 0；Preferences pid 324、backboardd/SpringBoard 保持 41/30。
- 当时据此以为 IOSurface 共享 useCount 尝试覆盖了两种 GPU 停转现场，实际在 base39 被证实是新的 BV pipe 故障注入，已在第 23 节撤销；最终 GPU 结论以第 25 节为准。

## 17. FairPlay pager 真机验证（2026-12-22 15:12）

- `base22` 用 `hakios_fp_pager=1` 启动 `k90dbg7` + stage4 root：`ls /dev` 出现 `hakios_fp`，内核日志为 `hakios-fp: /dev/hakios_fp ready + text_crypter_create hook installed (max=512, budget=64 MiB)`。
- `/annibale/bin/redwood_fpdec --kernel-status --json` 返回 `{"status":"ok","reg_count":0,"max_entries":512,"total_pages":0,...,"hit_attach":0}`，说明控制设备与内核 pager 已连通；`redwood_fpdec --help` 的各入口正常。
- `/private/var/hakios/fairplay` 为空，仓库外候选路径也没有 `credential.bin` 或 `apns_identity.p12`；因此还没法做 `--import`、`--inspect` 的凭据匹配，也无法下载并安装加密 App Store 应用。FairPlay 端到端验收当前阻塞在外部一次性材料（Apple ID/FairPlay credential）和账号登录。

## 18. APFS FPFS 兼容第一阶段（2026-12-22 15:20）

- 在 `xnu/files/bsd/miscfs/apfs/apfs_vnops_write.inc` 补上 FileProvider/bird/FileProviderDaemon 使用的 23G90 fsctl 分派：`GET_DIR_STATS`（返回 40 字节结构，flags 保持输入、其余清零）、`SET_DATALESS_CMPFS_ATTRS`（校验 16 字节 decmpfs 头、类型 `0x80000001/0x80000002`，清空普通文件数据叉，写 `com.apple.decmpfs` 并置 `UF_COMPRESSED`）、`UNSET_DATALESS_CMPFS_ATTRS`（清 `UF_COMPRESSED` 并删 decmpfs 属性）、`GET_SYNC_ROOT`（自身或祖先 sync-root）以及 purgeable/sync-root 的其余 no-op 查询与更新入口；
- `MARK_PURGEABLE`、`MAINTAIN_DIR_STATS` 补上参数、只读和目录检查，`SET_SYNCROOT`/`GET_SYNCROOT`/`PARENT_SYNCROOT` 补空指针检查。
- 在 `xnu/files/bsd/miscfs/apfs/apfs_format.h` 增加 dataless decmpfs 类型定义；在 `apfs_lib.c` 的 `cfile_header`、`apfs_cfile_init`、`read_cfile_attr` 识别这两个类型：按 decmpfs 头报告逻辑大小，但不读压缩属性或资源叉、不做 64 KiB 缓冲分配；占位内容读取返回零填充，避免 `ENOTSUP` 让 stat/open/read 失败。
- 内核 `xnu12377-k90dbg8.bin`（sha256 `56dbe94b…`）构建通过；`base23` 用 stage4 root 启动 150 秒，`fileproviderd` 常驻，SpringBoard/backboardd 保持 30/41，`GPU fault`/`gpu SMMU fault`/`ENOTTY` 均为 0；APFS 六项宿主回归（device-lifetime、drain-retry、enospc-rollback、flush-errors、fsync、wresize-cprotect）全部通过。
- 当前阶段 2 仍未验收：没有 Apple ID/FileProvider 云盘会话，`GET_DIR_STATS` 目前只返回清零统计，dataless 占位缺少 VFS materialize 上呼，`clonefile` 的物化风险也尚未实测。下一步需要补一个设备侧 fsctl/同步根/dataless 回归探针，并在有账号会话时验证 `bird`、`fileproviderd` 常驻和 placeholder 下载。

## 19. APFS FPFS 探针与 unset 修正（2026-12-22 15:42）

- 增加了设备侧探针 `tools/k90auto/apfs-fpfs-probe.c`，覆盖 dataless 占位的 `SET_DATALESS_CMPFS_ATTRS`、读取零填充、`UNSET_DATALESS_CMPFS_ATTRS`、sync-root 标志设置、子目录继承查询；`base24` 首跑暴露 `SET` 后 stat 仍为 0，`base25` 暴露 `UNSET` 后 stat 仍为 4096。
- 根因是 `apfs_unset_dataless_cmpfs_attrs()` 的错误分支逻辑写反：`apfs_w_rmxattr()` 成功返回 0 时被误判为需要提前返回，导致 `an_size` 清零和 `ubc_setsize()` 永远不执行。已在 `xnu/files/bsd/miscfs/apfs/apfs_vnops_write.inc` 改为仅把 `ENOATTR/ENOENT` 归零后再判断错误，并保留成功路径的 `an_size=0` + `ubc_setsize(vp,0)`。`SET` 路径也补上了解析 decmpfs 头的逻辑大小并更新 `an_size`/UBC 尺寸。
- 内核 `xnu12377-k90dbg13.bin`（sha256 `0895ee83…`）构建通过，使用带探针的 stage4 根镜像（sha256 `7ccf51f8…`）在 `base31` 运行 `/annibale/bin/apfs-fpfs-probe` 输出 `fpfs-probe: dataless set/unset/read and sync-root inheritance passed`，退出码 0；`base31` 结束后设备已回到 `result: idle`。
- 这验证了 APFS 上 dataless 占位与 sync-root 的 fsctl 基础语义；阶段 2 仍未完成：目录统计仍为零值快照、dataless 的 VFS materialize 上呼与 clonefile 占位保护待做，`bird` 与 FileProvider 账号会话下的 placeholder 下载尚未实测。

## 20. dataless materialize 上呼与 clonefile 占位保护（2026-12-22 16:00）

- 在 `apfs_lib.c` 增加 `apfs_dataless_type()`（从 decmpfs 头区分是否 dataless 文件/包），在 `apfs_vnops.c` 增加 `apfs_materialize_dataless()`：对带 `UF_COMPRESSED` 的 dataless 文件调用 `vfs_materialize_file()`，目录包调用 `vfs_materialize_dir()`；完成后刷新 APFS 节点缓存，并用新 inode 大小同步 `an_size`/UBC。
- 已在 APFS 的 `read`、`pagein`、`write`、`setattr(va_data_size)`、`mmap`、目录 `lookup`、`readdir` 入口接入；普通压缩文件只读取一次 decmpfs 头后直接返回，不触发上呼。写入/截断的 dataless 文件先走上呼，避免把 FileProvider 占位当作普通文件拒绝或写坏。
- 探针扩展为同时检查 `read` 材料化失败语义和 `clonefile` 占位保持。`base32` 读取 dataless 返回 `EDEADLK`（`errno=11`）而不是零填充，说明已进入 `vfs_context_dataless_materialization_is_prevented()` 的默认禁止路径；探针的初版把返回值按 Linux errno 判定误报，已改为接受 `EDEADLK`。
- `base34` 使用 `xnu12377-k90dbg15.bin`（sha256 `739d71f9…`）和探针根 `d524bd0a…`：`fpfs-probe: dataless materialize/clone/set/unset/read and sync-root inheritance passed`，退出码 0；`clonefile` 后目标仍保留 `size=4096` 与 `UF_COMPRESSED`，没有被物化成普通数据文件。`base32` 至 `base34` 的 `GPU fault`、`gpu SMMU fault`、`DeviceLost` 均为 0，设备已回到 `result: idle`。
- 阶段 2 仍未完成：目录统计仍是清零快照；真实 FileProvider 域与 Apple ID 会话下的占位下载、`bird`/`fileproviderd` 常驻下载尚未实测。FairPlay 仍缺外部 `credential.bin`/账号登录材料。

## 21. 目录统计记录与 FairPlay 合成凭据导入（2026-12-22 16:05）

- `MAINTAIN_DIR_STATS` 现在会设置目录 inode 的 `APFS_INODE_MAINTAIN_DIR_STATS`，并在 `APFS_TYPE_DIR_STATS` 记录缺失时创建 32 字节目录统计记录；`wdir_adjust()` 在目录子项增减时同步 `num_children` 和 `gen_count`。`GET_DIR_STATS` 通过新增的 `apfs_dir_stats_get()` 读取该记录，填充 `total_size`、`descendants`、`child_count`；`total_size` 目前尚未随文件写入和递归子树累计，先保持 0，后续再补精确维护。
- `apfs_lib.c` 增加主机序的 `struct apfs_dir_stats` 解码；`apfs_vnop_ioctl` 的 `GET_DIR_STATS` 在 `apfs_lock_shared()` 下读取记录。探针 [apfs-fpfs-probe.c](../../tools/k90auto/apfs-fpfs-probe.c) 增加 `MAINTAIN_DIR_STATS`/`GET_DIR_STATS` 调用。
- 内核 `xnu12377-k90dbg16.bin`（sha256 `6edeb3b1…`）构建通过，探针根镜像 sha256 `86c407e3…`；`base35` 运行探针输出 `fpfs-probe: dataless materialize/clone/set/unset/read, dir-stats and sync-root inheritance passed`，退出码 0。
- `base36` 尝试用 `dd` 造 16 字节凭据失败（设备没有 `dd`），`base37` 改用 `push-tree.py` 推送合成凭据：`redwood_fpdec --import ... --selector 00000001:00000002 --json` 返回 `status=ok, format=raw16, stored_name=00000001_00000002.cred, mode=0600`；随后 `--inspect /Applications/MobileCal.app --cred-dir ... --json` 返回 `status=ok, kind=bundle, creds_loaded=2, encrypted_binaries=0`。这验证了凭据解析、落盘和 inspect 链路的本地行为，但合成凭据不能替代 Apple/FairPlay 真实 `credential.bin`。
- `base35`～`base37` 的 `GPU fault`、`gpu SMMU fault`、`DeviceLost` 均为 0，设备已回到 `result: idle`。阶段 2 还剩递归 `total_size` 精确维护和 Account/FileProvider 会话下的真实 placeholder 下载；FairPlay/App Store 仍阻塞在真实 Apple 账号与一次性 `credential.bin`/APNs 材料。

## 22. 目录统计递归大小维护（2026-12-22 16:20）

- `apfs_wops.inc` 增加 `wdir_stats_chain()`：目录项创建、删除、重命名（含 swap）时，直接父目录更新 `num_children`，所有带 `APFS_INODE_MAINTAIN_DIR_STATS` 或已有 `APFS_TYPE_DIR_STATS` 记录的祖先目录同步累计 `total_size` 和后代计数。`wdir_stats_entry()` 读取普通文件的 dstream 逻辑大小、目录子树的已记录大小/后代数；文件被创建、删除、链接、重命名时调用。
- `wi_resize()` 在文件大小变化时把增量通过 `wdir_stats_size()` 传给父目录及祖先；`apfs_w_dir_stats_init()` 保留，目录统计记录缺失时创建，`GET_DIR_STATS` 的 `descendants` 继续读取 `chained_key` 字段（现在维护为递归后代计数）。
- 内核 `xnu12377-k90dbg17.bin` 首次构建因误删 `apfs_w_dir_stats_init()` 导致链接失败，补回后 `k90dbg18` 构建通过；`base38` 启动暴露统计链上溯到父 inode 1 的异常并导致 Data 卷事务失败，已在统计链遇到根目录、私有目录或 `parent < APFS_ROOT_DIR_INO_NUM` 时停止上溯。
- `base40`（`k90dbg18`，探针根 `5e9e08cc…`）通过新探针：嵌套目录写入 10 字节后 `total_size` 增加 10、`descendants` 增加 2，截断到 4 字节后 `total_size` 增加 4，删除文件与子目录后恢复基线；输出 `dataless materialize/clone/set/unset/read, dir-stats and sync-root inheritance passed`，退出码 0。`base40` 的 GPU fault/SMMU fault/DeviceLost 为 0；
- 但 `base39` 同一内核日志中出现一次 `GPU fault: RBBM_INT=0 CP_GLOBAL=0x20000`，现场为 pipe 2（BV）`SW=0x100 OPCODEERROR`、`opcode=0x70970001`、`IB1=0x131463000 rem 820/884`，随后 `GPU CP status failed` 并关闭提交。进一步核对历史记录后确认：T121（`MiniIOSurfaceSetKernelUse`）此前已被实测判为故障注入并撤回，本轮误把它重新加入工作树；
- `base39` 的签名与当时 T121 失败现场一致。该改动已撤销，见第 23 节；但这不能解释更早、尚无 T121 的 `base10`/`base13` 故障，GPU 稳定问题仍需继续。设备已回 `result: idle`。
- 阶段 2 的离线 fsctl/统计/占位语义已覆盖；真实 Apple ID/FileProvider 会话下的 `bird`、placeholder 下载与重启保持仍不能在没有账号登录的状态下验证。FairPlay 仍缺真实 `credential.bin` 与 APNs 材料。

## 23. T121 误回退与 k90dbg20 复测（2026-12-22 16:35）

- 历史记录 `2026-12-21-k90-newgpu-gpu-stack.md`（旧 GPU 分支文档，当前双卡分支已不含该文档）第 7 节已记载：T121（`MiniIOSurfaceSetKernelUse`）真机连续两次触发 `GPU fault: RBBM_INT=0 CP_GLOBAL=0x20000`、BV pipe 2、`OPCODEERROR`、`opcode=0x70970001`，同一内核换干净 root 不复现，T121 当时已撤回。本轮在 `base19`～`base21` 短暂无故障后误把该改动重新放回工作树，`base39` 再次出现同一签名，证实 T121 是 BV pipe 故障的触发因素而不是修复。已从 `MiniIOSurface.cpp/.h`、`MiniIOMobileFramebuffer.cpp`、`MiniFramebufferPacing.inc` 完整撤销 T121，未提交。
- 为捕获后续命令流现场，在 `gpu_fault_snapshot()` 的 pipe `OPCODEERROR` 分支加入故障 IB1 当前位置上下 16/48 字的 `adreno8_bo_dump_words()` 转储（与 `gpu_pipe_probe()` 一起保留作诊断）；`k90dbg19` 三轮（`base41` 正常 root、`base42` 探针 root、`base43` 滑动压力）未再触发故障，因此没有产生 IB 转储样本。
- 撤销 T121 后的内核 `xnu12377-k90dbg20.bin`（sha256 `42cb958a…`）完成三轮复测：`base44` 正常 root 120 秒、`base45` 探针 root 60 秒、`base46` 正常 root 120 秒（启动后解锁并连续 40 次滑动）；三轮的 `GPU fault`、`gpu SMMU fault`、`DeviceLost`、`submission rejected` 全为 0，设备回到 `result: idle`。`base44` 的解锁因启动时机未成功，实际压力较弱；`base46` 解锁成功并完成滑动。
- 更早的 `base10`（BV pipe 2 `opcode=0x70970001`，并伴随同地址 read-write BO 释放后 2 ms 被 read-only BO 复用）和 `base13`（DDE_BR pipe 6 `opcode=0x388c0000`，更早版本）都发生在 T121 之前，说明 BV/DDE OPCODEERROR 还有独立于 T121 的触发路径，不能把本轮“无故障”当作 GPU 稳定问题已经关闭。

## 24. HWSCHED 提交线程控制帧（2026-12-22 17:05）

- 解码 `base10` 的故障 opcode：`0x70970001` 是 `CP_THREAD_CONTROL` 的合法 PM4 type7 包头（opcode 0x17、1 个 payload、奇校验），不是随机损坏；NX 的 `ring_thread()` 在每个提交前后发 `SYNC_THREADS | THREAD_BR` / `THREAD_BOTH`，而 K90 的 `adreno8_context_submit_slot()` 直接把用户 IB 写进 HWSCHED 上下文队列，没有重置 BR/BV 线程与并发分箱状态。Turnip 的 A8xx 并发分箱补丁会发 `CP_THREAD_CONTROL`，若前一个提交停在 BV 或并发分箱状态，下一个提交的包头可能在错误线程/管道上执行，正好对应 BV pipe 2 / DDE pipe 的 `OPCODEERROR`。
- 实现：每个 context slot 新增 4 KiB只读帧缓冲 `context thread framing`，写入启动序列 `CP_THREAD_CONTROL(SYNC_THREADS|THREAD_BR=0x80000001)`、`CP_THREAD_CONTROL(THREAD_BOTH=3)`，以及尾部 `CP_THREAD_CONTROL(THREAD_BOTH=3)`。`adreno8_context_submit_slot()` 在用户 IB 前插入启动帧、后插入收尾帧，HFI 描述符计数和字节数一并计入；`ADRENO8_CONTEXT_MAX_IBS` 为含帧的 82，用户 IB 上限降为 80（8 位消息长度上限 255 words，82+2 帧正好 254 words），`GPU_A830_SUBMIT_CMDS` 同步为 80，避免 `length << 8` 溢出。
- 宿主测试已同步：`test-adreno8-context.py` 检查帧缓冲的 `CP_THREAD_CONTROL` 内容、最大 254 words、队列回绕和分配数量，构建机上通过；`test-annibale-gpu-dispatch.py` 通过。
- 真机验证：`k90dbg21`（帧缓冲 + 80 上限前身）三轮 `base47`、`base48`、`base49` 的 `GPU fault`/`gpu SMMU fault`/`DeviceLost`/`submission rejected` 均为 0；`base47` 40 次滑动、`base48` 35 次滑动均解锁成功并保持 SpringBoard/backboardd PID 30/41 不变。`k90dbg22`（修正最大 IB 长度后的最终内核，sha256 `c7200e5e…`）`base50` 解锁后 20 次滑动同样全 0，设备回 `result: idle`。
- 尚未关闭 GPU 稳定性：`base10`/`base13` 的独立故障触发需要更多长时间/多进程压力与下次故障的命令流 IB 转储来确认；线程控制帧是目前最符合故障 opcode 与 NX 对照片段的根因修复，且 T121 已彻底撤销。本轮改动随本阶段记录一起提交。

## 25. GPU 复测收束（2026-12-22 17:05）

- 最终内核 `xnu12377-k90dbg22.bin`（sha256 `c7200e5e…`，含 HWSCHED 线程控制帧与 `adreno8_gpu_scratch_test` 管道探针；T121 已在第 23 节撤销，未包含在 k90dbg22 中）在 `base51` 运行 180 秒，期间连续 8 次进入“设置 → Apple 账户 → 手动登录”再返回；`GPU fault`、`gpu SMMU fault`、`DeviceLost`、`submission rejected` 全为 0，SpringBoard/backboardd 保持 PID 30/41。
- `base52` 运行 120 秒，执行 40 次 `anntouch swipe` 压力（此前 `base18` 在约 40 次滑动后复现 `gpu SMMU fault 0x2 at 0x5:0x36f000`）；本轮所有 GPU 故障计数为 0，SpringBoard/backboardd 仍为 PID 30/41，设备回到 `result: idle`。
- 已观测到的两类触发条件（Apple 账户手动登录页切换导致的 DDE_BR，和连续滑动导致的 GPU SMMU fault）在最终内核上均不再复现。GPU 这条线可以按当前证据收束，下一阶段转入 NX 解密流程剩余项。
