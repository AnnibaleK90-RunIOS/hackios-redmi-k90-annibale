# 按 NX789J v76 移植 Apple ID、App Store 与 iCloud（非 ADP）执行文档

日期：2026-12-21。状态：执行计划，未改动代码，未上机验证。适用：REDMI K90（`annibale`），iOS 26.6.2（`23G90`），XNU 12377.121.6。

NX789J 上游基线：`GIT-LINCC/nx789j-hakios-ios26` 的 `v76`（`2399474`，2026-12-13）。K90 基线：顶层 `86b401f`、内核 `3dab5d0`、用户态 `43b2627`（均为 `K90-NewGPU` 分支当前提交）。

## 1. 目标与非目标

目标是在 K90 上补齐四项能力，并保持现有可亮屏解锁、Wi-Fi、基带与 GPU 现场不退化。

- Apple ID 与 iCloud（非 ADP，标准数据保护）：本机登录、二次验证、iCloud 存储空间与备忘录可用，运行期不依赖 macOS 主机。
- APNs：`apsd` 常驻并直连 Courier，取得主 Token 与 Per-App Token，能注册 Topic。
- App Store：原生商店登录、搜索、下载；加密应用安装后可直接启动。
- 可复现：每个零件有来源、构建命令、验收判据和关闭开关；外部一次性材料不入库。

非目标：iCloud 高级数据保护（ADP）、Face ID/Touch ID、Apple Intelligence。这些依赖真 SEP 或 ANE，不在本方案范围。

## 2. 基线事实

### 2.1 K90 侧（已核对源码）

- 用户态为 arm64e，构建入口是 `hackios-xnu-userland/userland/build.sh`，顶层 `tools/k90auto/package.py` 把 `userland/root` 打成 `/annibale` 辅助盘。
- 内核支持 `kern.exec_inject`：`userland/src/boot/init.c` 读 `/etc/inject.conf`（每行 `LIBRARY NAME...`，整份缓冲 4096 字节）交给该 sysctl，按进程注入 dylib。
- `/private/var` 是 K90 自己的可写 APFS 数据卷，系统卷 23G90 原版用户态；`/LaunchDaemons` 由 `init_mount.inc` 挂到 `/flash/System/Library/LaunchDaemons`。
- `apfs_vnop_ioctl` 只在 `xnu/files/bsd/miscfs/apfs/apfs_vnops_write.inc` 处理 `F_FULLFSYNC`、`F_BARRIERFSYNC`、`FSIOC_CAS_BSDFLAGS`，没有 FPFS 需要的 `APFSIOC_*`。
- `apfs_format.h` 已有 `APFS_INODE_IS_SYNC_ROOT`、`APFS_INODE_MAINTAIN_DIR_STATS`、`APFS_TYPE_DIR_STATS`、`APFS_INO_EXT_TYPE_ORIG_SYNC_ROOT_ID` 等常量，但未接进 vnops。
- `apfs_wclone.inc` 的 clonefile 是整份复制，没有 extent 引用计数与 CoW；头注释明确写了这一点。卷能力已经声明 `VOL_CAP_INT_CLONE`。
- 内核有原版 `text_crypter_create_hook_set`（`osfmk/kern/page_decrypt.c`）与 `apple_protect_pager`，没有任何 FairPlay 驱动、`/dev/hakios_fp` 或页解密回调实现。
- `mkjobs.py` 的 DENY 含 `bird`、`keybagd`、`fairplayd.H2`；`apsd` 不在 DENY 也没进默认 `IOS_JOBS`。默认任务里 `cloudd` 已放行，注释记录过它的 Persona 崩溃与 `nsurlsessiond` 依赖。
- `build.sh` 的 `STOREFRONT=1` 会向 `appstored`、`AppStore` 注入 `libannibale-store.dylib`，向 `fairplayd.H2` 注入 `libannibale-fairplay.dylib`；默认不开。
- 本工作区 `hackios-xnu-userland/ios26` 只有 `fetch.sh` 与 `full-system.py`，`ios26/rootfs` 尚未展开；核对 daemon 与符号前先运行 `fetch.sh`。
- 现有 `userland/src/sapd` 是 Unicorn 模拟 macOS CoreFP 的 Mescal 签名服务（`127.0.0.1:8099`），和 NX 这条账号链不是同一个东西。

### 2.2 NX789J 侧（上游自报，待 K90 复验）

上游 README 声明 v76 支持非 ADP 的 Apple ID、App Store 与 iCloud，并列出下面这些零件。

- `userland/redwood_anisetted.mm` + `redwood_anisette_util.h`：本地回环 Anisette 服务，`127.0.0.1:6969`；基于 `apple-auth` v0.1.3 与 MbedTLS 3.6.2，软件 ADI，状态在 `/private/var/hakios_sapd/adi/`。
- `userland/inject_store26.m`：约 1.48 万行，按 `getprogname()` 分流的统一 dylib，覆盖 GSA、AuthKit/AARequest、`akpu→cku` Keychain、cloudd Persona、CDP 守卫、apsd 等。
- `userland/inject_fp26.c` 与 `userland/redwood_fpdec.c`：安装期 SINF 放行、文件提供器适配、FairPlay 凭据导入与每页密文数据。
- `patches/xnu-12377/added/bsd/dev/hakios_fairplay.c` 与 `HakiosFairPlayCore.h`：内核按页 FairPlay 解密；配套 `patches/xnu-12377/vm-apple-protect-decrypt-err.patch`。
- `patches/xnu-12377/added/bsd/hfs/hfs_fpfs_compat.h` 及 HFS 补丁：把 FPFS 需要的 APFS fsctl 语义做在 HFSX 上，支撑 `bird`/`fileproviderd`。
- `scripts/apns/`：一次性 macOS 15 签发 `apns_identity.p12` 的脚本；`scripts/fairplay/`：一次性 Intel macOS 虚拟机加设备侧 arm64e 中继提取 `credential.bin` 的套件。
- 上游文档自报 `apsd` 连接、主/Per-App Token、41 个 Topic 注册与备忘录同步；第三方应用推送横幅的端到端记录没有在公开文档中找到。这些数字按待复验处理。

## 3. 零件映射

| 零件 | NX 来源 | K90 落点 | 处理方式 | 阶段 |
|---|---|---|---|---|
| Anisette 服务 | `redwood_anisetted.mm`、`redwood_anisette_util.h`、`com.redwood.anisetted.plist` | `/annibale/bin/redwood_anisetted` + 自定义 LaunchDaemon | 编译搬入，路径改为 `/annibale`；保留同一状态目录 | 1 |
| 账号/iCloud 注入库 | `inject_store26.m` | `/annibale/lib/libredwood26_store.dylib` | 编译搬入，按 K90 进程清单写 `/etc/inject.conf` | 1、3、4 |
| APFS FPFS 语义 | `hfs_fpfs_compat.h`、HFS 补丁 | `xnu/files/bsd/miscfs/apfs/*` | 不搬 HFSX；按 APFS 原生 inode/目录统计实现同名 fsctl | 2 |
| APNs 身份与注入 | `inject_store26.m` PART 4F、`scripts/apns/` | `apsd` 注入 + `/private/var/hakios_sapd/apns_identity.p12` | 搬入；p12 一次性从 macOS 15 签发 | 3 |
| FairPlay 内核 pager | `hakios_fairplay.c`、`HakiosFairPlayCore.h`、错误处理补丁 | `xnu26/files/bsd/dev/` 与 `bsd/conf/files` 补丁 | rebase 到 K90 内核树 | 4 |
| 安装与文件提供器注入 | `inject_fp26.c` | `/annibale/lib/libredwood26_fp.dylib` | 搬入；HFSX 专属的 `/private/var` shim 不启 | 2、4 |
| FairPlay 用户态工具 | `redwood_fpdec.c`、`redwood_fpdec.h` | `/annibale/bin/redwood_fpdec` | 搬入；`--resign` 改为 K90 的 ldid 路径 | 4 |
| 凭据库 | `scripts/fairplay/` | `/private/var/hakios/fairplay/*.cred` | 一次性提取，不入库 | 4 |

## 4. 阶段 0：基线与一次性材料

### 4.1 分支与现场

- 顶层、`hackios-xnu-kernel`、`hackios-xnu-userland` 各自从当前提交新建工作分支（建议 `K90-AppleServices`），不动 `K90-NewGPU`。
- 保留当前可启动镜像与备份；每轮只改一个阶段，先宿主检查，再真机。
- 构建机需要 macOS 与 Xcode；内核按 `hackios-xnu-kernel/README.md` 的 `xnu26/apply.sh`、`build-macos.sh`、`export.sh` 流程走。当前 Linux 工作区只做源码与文档整理。
- 展开 K90 rootfs：`cd hackios-xnu-userland/ios26 && ./fetch.sh`（需要自备 IPSW）。之后核对 `/System/Library/LaunchDaemons` 中每个目标的真实 `Label`。
- 引入 NX 源码时保留文件头与来源说明；NX 仓库为 MPL-2.0，`hakios_fairplay.c` 文件头为 MIT。K90 自身为 MIT。

### 4.2 一次性外部材料

- [APNs p12] 在 macOS 15（Intel 或 Apple Silicon 均可，临时关闭 SIP，装 Xcode CLT）跑 NX `scripts/apns/mint_macos_apns_identity.sh`，产物 `apns_identity.p12` 有效期约一年。它由 `albert.apple.com` 单独签发，不绑 NX 硬件，换机型可用；运行时不需要这台 Mac。
- [FairPlay 凭据] 按 NX `docs/fairplay_appstore_guide.md` 与 `scripts/fairplay/README.md`，用一台 Intel macOS Sequoia 虚拟机加设备侧 arm64e 中继提取 16 字节 `credential.bin`，每个 Apple ID 做一次，结果连同选择器 `<8hex_user>:<8hex_key>` 保存。K90 同为 arm64e Darwin，中继可跑；推送与执行改用 `tools/k90auto/devpush.py`、`rsh.py`，lldb 步骤留在虚拟机里。
- [可选 NAC] 仅当首次 iCloud 登录命中 `setup.icloud.com` 的 NAC 校验（0 字节 400、`AAError -4411`）时，才临时开 NX `macos_nac_relay`，配置 `/private/var/hakios_sapd/nac_signer.conf`，账号落盘后删除。
- 上述材料放仓库外，权限 0600，不进 Git、不进发布包。当前不存在纯 K90 本机完成身份初始化的路径。

## 5. 阶段 1：用户态身份链

本阶段不碰内核，只做 Anisette、注入库与 daemon 放行，验证 Apple ID 登录和 iCloud 基础服务。

### 5.1 源码与依赖

- 新建 `userland/src/nx789j/`，放入 `redwood_anisetted.mm`、`redwood_anisette_util.h`、`inject_store26.m`、`com.redwood.anisetted.plist`，文件头保留来源与许可证。
- 准备 arm64e 静态库 `libapple_auth_adi_arm64e.a`、`libmbedcrypto_arm64e.a` 与对应头文件：`apple-auth` v0.1.3、MbedTLS v3.6.2。构建机放在仓库外目录，变量记作 `AAPL_DEPS`。
- 编译参数照 NX `scripts/pack/pack_t155_full_platform.py` 中 2.10f、2.10h、2.10i 段：`-arch arm64e -isysroot <IOS_SDK> -miphoneos-version-min=26.0`；`inject_store26.m` 用 `-Os -fobjc-arc -fblocks -dynamiclib -framework Foundation -framework CoreFoundation -framework Security -lobjc`，`-install_name` 指向最终 `/annibale/lib/...`；`redwood_anisetted.mm` 用 C++20，链接上述两个静态库与 `Foundation`、`Security`。
- 产物落位：`root/bin/redwood_anisetted`、`root/lib/libredwood26_store.dylib`。ad-hoc 签名沿用 K90 的 `sign_adhoc`。
- 核对：`file` 显示 `arm64e (caps: PAC00)`；`otool -L` 不依赖 `PrivateFrameworks`；`strings` 含 `127.0.0.1:6969`、`midFinishProvisioning`、`kbsync`、`/v1/fairplay/status`、`/v1/fairplay/scan`。

### 5.2 注入清单

在 `userland/build.sh` 的 `INJECT` 追加一行，指向 `libredwood26_store.dylib`。阶段 1 只放账号与 iCloud 进程，不要一开始就塞满。

- 阶段 1：`accountsd appleaccountd akd mobileactivationd amsaccountsd amsengagementd storekitd itunesstored jetpackassetd itunescloudd amsondevicestoraged adprivacyd promotedcontentd absd installd installcoordinationd cdpd cloudd cloudphotod dataaccessd calaccessd com.apple.sbd ProtectedCloudKeySyncing ind familycircled passd`。
- 阶段 2 追加 `bird`；阶段 3 追加 `apsd`；阶段 4 追加 `AppStore appstored`。
- 暂不放 `Preferences`：K90 已在它里面注入 `libannibale-sb26.dylib`，两套钩子共存未验证；登录 UI 确需时再单独合并验证。
- 暂不放 `Weather WeatherWidget weatherd Maps`：K90 的天气/地图签名走现有 `sapd`，等账号链稳定后另行评估是否替换。
- 检查打包后的 `/etc/inject.conf` 总长小于 4000 字节；`init.c` 的缓冲是 4096 字节，截断后尾部进程会静默失去注入。
- `STOREFRONT=1` 与阶段 4 的 `AppStore`/`appstored` 钩子二选一，未验证共存前不要同时开。

### 5.3 daemon 放行与内存保护

- 在 `userland/build.sh` 的默认 `IOS_JOBS` 增加阶段 1 需要的 label（实际字符串从 rootfs 的 plist `Label` 抄，不凭记忆猜）：`cloudd`、`accountsd`、`appleaccountd`、`akd`、`cdpd`、`cloudphotod`、`sbd/SecureBackupDaemon` 及其 `.concurrent`、`ckdiscretionaryd`、`ind`、`familycircled`、`passd`。用显式 label 走 `mkjobs.py`，保留原 plist 的 `RunAtLoad`/`KeepAlive`。
- `package.py` 的 `add_rest_jobs` 会剥掉 `RunAtLoad`/`KeepAlive`，`add_extra_jobs` 会强制 `RunAtLoad=true`、`KeepAlive=false`；这两条路径都不适合 `apsd`/`cloudd` 这类需要常驻与重启的任务。
- `mkjobs.py` 的 DENY 里 `bird` 要去掉或构建时传 `ALLOW=bird`；`keybagd` 暂不放行。NX 靠注入库把 Keychain 保护类从 `akpu` 落到 `cku`，如果 `akd`/`cloudd` 仍写不进 `keychain-2.db`，再单独立项评估 `keybagd`，不要顺手打开。
- 按 NX 指南调整 Jetsam：`com.apple.apsd`（阶段 3）、`SecureBackupDaemon`、`ckdiscretionaryd` 的 `ActiveSoft`/`InactiveHard` 提到 48/32 MiB；在生成 `/LaunchDaemons` 后的一小段 plist 处理里改（类似 `package.py` 现有的 `JOB_USERS`、`LATE_JOBS`）。NX 实测 `apsd` 稳态 RSS 约 26.6 MiB，原厂 24 MiB 上限会被误杀。
- K90 源码里没有找到 NX 的 `xpc-sink` 配置；仍需在真机确认这些 label 真的出现在 launchd 缓存并存活，而不是只被注册为占位服务。

### 5.4 数据卷与 Anisette plist

- 数据卷补目录：在 `userland/var.skel.extra` 增加 `d 700 0 0 /private/var/hakios_sapd`、`d 700 0 0 /private/var/hakios_sapd/adi`。父目录在前，且不能与模板已有目录重复，`package.py` 会拒绝重复项。
- 新建 `userland/var/hakios_sapd/anisette_url.txt`，内容 `http://127.0.0.1:6969`；`build.sh` 会把它写成骨架里的文件项。Anisette 服务只在首次 GET 时惰性注册 ADI，之后离线出 OTP。
- `com.redwood.anisetted.plist` 按 NX 原样保留语义：`Label=com.redwood.anisetted`，`ProgramArguments=["/annibale/bin/redwood_anisetted"]`，`UserName=root`，`RunAtLoad=false`，`KeepAlive.PathState` 指向 `/private/var/hakios_sapd/anisette_url.txt`，`EnablePressuredExit=false`，`JetsamPriority=100`，`ThrottleInterval=1`，日志到 `/private/var/anisetted.log`。
- 把它放到 `userland/` 并在 `build.sh` 复制进 `root/LaunchDaemons`，和现有自定义 plist 一起被 `mkcache.py` 收进缓存。不要让 `package.py` 的 `add_extra_jobs` 改写它的 `KeepAlive`。
- 启动顺序：文件存在时任务随 launchd 拉起；Anisette 监听早于 `cloudd`/`accountsd` 首个请求最好，冷启动竞态按 NX 记录会自动恢复，但真机要确认没有持续 `AKAnisetteError -8025`。

### 5.5 本阶段验收与回滚

- 真机命令走 `python3 tools/k90auto/rsh.py <ROUND_DIR> ps`、`ls /private/var/hakios_sapd`、`cat /private/var/anisetted.log`（K90 `annsh` 支持 `ps`、`cat`、`ls`）。
- 判据：Anisette 进程存活；`cloudd`、`accountsd`、`akd` 不反复崩溃也不空转；设置里能看到 iCloud 存储空间；备忘录能建一条并同步；没有连续 `401` 或二次验证 `-8004` 风暴；账号设备列表里会出现软件身份，这是预期结果。
- 回滚：撤掉 inject 行与 label，恢复 `com.redwood.anisetted.plist` 的启用条件（删除 `anisette_url.txt` 即可让任务不再保活）。本阶段不改内核，回滚不动系统盘。

## 6. 阶段 2：APFS 的 FPFS 兼容

K90 不需要 NX 的 HFSX 和 Journal；要补的是 APFS 上同一组语义。当前 `apfs_vnop_ioctl` 缺下面这些命令，全部按 `_IOW('J', ...)` 的 23G90 数值在 `xnu/files/bsd/miscfs/apfs/apfs_vnops_write.inc` 里分派。

| 命令 | 数值 | 用途 |
|---|---:|---|
| `APFSIOC_MAINTAIN_DIR_STATS` | `0x80084a02` | 开启目录递归统计维护 |
| `APFSIOC_GET_DIR_STATS` | `0xc0284a20` | 读目录统计 |
| `APFSIOC_SET_DATALESS_CMPFS_ATTRS` | `0x80104a39` | 设置 dataless decmpfs 占位属性 |
| `APFSIOC_UNSET_DATALESS_CMPFS_ATTRS` | `0x80044a7a` | 清除 dataless 属性 |
| `APFSIOC_SYNC_ROOT_GET_FLAG` | `0x40044a48` | 查询 sync-root 标志 |
| `APFSIOC_SYNC_ROOT_SET_FLAG` | `0x80044a48` | 设置 sync-root 标志（大写为 `_IOW`） |
| `APFSIOC_GET_SYNC_ROOT_ID` | `0x40084a4a` | 取 sync-root 标识 |
| `APFSIOC_GET_SYNC_ROOT` | `0x40084a73` | 取 sync-root 信息 |
| `APFSIOC_MARK_PURGEABLE` | `0xc0084a44` | 标记可清除文件 |
| `APFSIOC_GET_PURGEABLE_FILE_FLAGS` | `0x40084a47` | 查询可清除标志 |
| `APFSIOC_GET_PURGEABLE_FILE_FLAGS_EXT` | `0x40104a7b` | 扩展查询 |
| `APFSIOC_SET_PURGEABLE_EXT` | `0xc0304a6f` | 设置扩展可清除状态 |
| `APFSIOC_UPDATE_PURGENCY_RESTORE` | `0xc0184a4f` | 恢复紧急度 |
| `APFSIOC_REVOKE_CHILDREN` | `0xc0084a5e` | 撤销子项 |
| `APFSIOC_GET_PURGEABLE_STATS` | `0x40304a6d` | 可清除统计 |
| `APFSIOC_GET_PURGEABLE_STATS_EXT` | `0xc0e84a70` | 扩展统计 |
| `APFSIOC_QUERY_PURGEABLE_BYTES` | `0xc1104a71` | 查询可清除字节数 |

实现顺序与注意点如下。

1. sync-root 直接落在 APFS 原生结构：复用 `apfs_format.h` 的 `APFS_INODE_IS_SYNC_ROOT`、`APFS_INODE_MAINTAIN_DIR_STATS`，ID 用 inode 编号；不要照搬 NX 的 HFS 卷级 xattr 表，那是 HFS 没有 APFS inode 字段时的替代。
2. 目录统计按 `APFS_TYPE_DIR_STATS` 记录维护，至少在创建、删除、重命名、写文件时更新；可先让计数与大小近似可用，再补精确回收。
3. dataless decmpfs 类型 `0x80000001`（文件）与 `0x80000002`（包）要在读取大小、打开、clone、setattr 时按占位处理。K90 `apfs_lib.c` 目前只认 zlib、raw、lzbitmap 的 attr 与 rsrc 形式，遇到未知类型会打日志拒绝，需要加这两个类型的占位分支；`UF_COMPRESSED` 的判定也要同步。
4. clonefile 是最大缺口：`apfs_wclone.inc` 会读出数据整份复制，既会物化 dataless 文件，也不满足 FPFS 对原子克隆与空间共享的预期。第一步先做「dataless 占位不读数据、直接克隆元数据」，普通文件继续整份复制；如果 `bird` 在真机上仍要求 CoW 语义，再评估给 extent 加引用计数，这项不要和本阶段其他改动捆在一起。
5. `inject_fp26.c` 里 `fileproviderd` 的 `FPDVolume HFSX /private/var` 适配是 HFSX 专用，在 K90 的原生 APFS 上不启用；保留 `com.apple.DocumentManager.Service`、QuickLook、Sharing 与安装相关钩子（阶段 4）。
6. 判据：`bird` 与 `fileproviderd` 常驻且不再因 fsctl 失败重启；`/private/var/mobile/Library/Mobile Documents` 出现并能被「文件」看到；把 iCloud 云盘里的一个 placeholder 点开能下载；重启后状态保持。NX 的「0.0% CPU」是它 HFSX 上的读数，K90 只要求稳态不空转。

## 7. 阶段 3：APNs

- 注入清单加 `apsd`；把 `apsd` 的 label 显式加进 `IOS_JOBS` 并保留原 plist 的常驻语义；Jetsam 按 48/32 MiB 抬高。
- 主路径 `/private/var/hakios_sapd/apns_identity.p12`，回退路径 `/private/var/mobile/Library/ApplePushService/apns_identity.p12`；均 `0600 mobile:mobile`，注入库会硬拒绝 0644 或组/全局可写文件。这与 NX 的常量路径一致，直接沿用即可。
- 数据卷骨架补 `d 700 0 0 /private/var/hakios/fairplay`、`d 755 501 501 /private/var/mobile/Library/ApplePushService`；证书文件不进仓库，上机后推送并改权限。
- 注入库在 `apsd` 内做 4 个 `APSIdentityUtilities` 开关、2 个 `APSKeychainClientIdentityProvider` 钩子与 `SecPKCS12Import` 内存加载；这些依赖 23G90 的 `ApplePushService` 类名，K90 rootfs 同版本，真机仍要用 `nm`/`otool` 核对类与方法确实存在。
- 判据分四层，不把前一层当后一层：进程存活且 RSS 稳定；`netstat` 看到 `courier.push.apple.com:5223` 已连接；`aps.db` 出现主 Token、Per-App Token 与 Topic 注册；Apple ID 二次验证推送与备忘录同步到达。第三方应用通知横幅作为最后一层单测，上游文档没有公开存档，K90 必须自己录一次。
- 注意 p12 约一年过期；过期后按阶段 0 重新签发，不需要重做 Apple ID 登录或 `credential.bin`。

## 8. 阶段 4：内核 FairPlay 分页解密与 App Store

### 8.1 内核侧

- 搬 `hakios_fairplay.c`、`HakiosFairPlayCore.h` 到 `hackios-xnu-kernel/xnu26/files/bsd/dev/`（或 `xnu/files/bsd/dev/`，按“12377 专用”放前者），在 `bsd/conf/files` 增加 `bsd/dev/hakios_fairplay.c standard`。
- 用 K90 的 `xnu26/apply.sh`、`export.sh` 流程生成补丁与 `series`，不要手改编号；同版本上游 `vm-apple-protect-decrypt-err.patch` 逐块 rebase 到 K90 的 `vm_apple_protect.c`。
- 入口是 K90 原有的 `text_crypter_create_hook_set`，不需要另造 hook；驱动初始化时注册，`/dev/hakios_fp` 作为 root-only 控制设备，接受每页 32 字节记录的 `REGISTER`/`UNREGISTER`/`FLUSH_ALL`/`GET_STATS`。
- 保留启动参数 `hakios_fp_pager=0` 作为总开关；先确认开关为 0 时 K90 原有启动、APFS、Wi-Fi、基带、GPU 行为不变，再打开。
- 构建在 macOS 上按 `hackios-xnu-kernel/README.md` 执行，产物登记与刷入走 `tools/k90auto/` 现有流程。这里没有从 Linux 直接构建 K90 内核的路径。

### 8.2 用户态侧

- 编译 `redwood_fpdec.c`（`-Os -Wall -Wextra -Werror`，只依赖 CommonCrypto 与 libSystem），落 `/annibale/bin/redwood_fpdec`。默认凭据目录是 `/private/var/hakios/fairplay`，默认 `--resign` 的 ldid 是 `/var/jb/usr/bin/ldid`；K90 没有 `/var/jb`，按设备上实际 ldid（TrollStore 侧或自备静态 ldid）传 `--resign`。
- 编译 `inject_fp26.c` 为 `libredwood26_fp.dylib`，注入 `fileproviderd`、`LocalStorageFileProvider`、`runningboardd`、`SharingUIService`、`SharingViewService`、`QuickLookUIExtension`、`Preview`、`VoiceMemos`、`com.apple.MobileInstallationHelperService`、`installd`、`installcoordinationd`、`com.apple.DocumentManager.Service`。HFSX 的 `FPDVolume` shim 不启。
- `redwood_fpdec` 的按需触发由 `redwood_anisetted` 的 kqueue 监听完成（`.rw_fpdec_req_*` 与 `/private/var/containers/Bundle/Application/.rw_fpdec_armed`），所以 Anisette 进程必须一直活着。
- 注入清单加 `AppStore appstored`；若与 `STOREFRONT=1` 冲突，改关旧注入，或在确认 NX 钩子覆盖 storefront 默认值后删掉 K90 旧钩子。`fairplayd.H2` 保持 DENY，本路线不靠它。

### 8.3 凭据与 App Store 流程

- 导入：`redwood_fpdec --import <credential.bin> --dir /private/var/hakios/fairplay --selector <8hex_user>:<8hex_key>`，生成 `0600` 的 `<user>_<key>.cred`；也可用 `--cred-dir` 临时目录。凭据文件不入库、不入发布包。
- 下载与安装：`appstored` 登录后下载加密 IPA；`installd` 的 SINF 校验由 `inject_fp26` 放行；安装收尾时请求触发 `redwood_fpdec --bundle ... --kernel-register`，驱动登记页记录；应用启动时按页解密，磁盘仍是原厂密文与原签名。
- 判据：`/dev/hakios_fp` 存在；`redwood_fpdec --inspect <App.app> --json` 显示凭据匹配；App Store 装一个免费应用后桌面图标能直接启动，杀进程再开仍可启动；重启后仍可启动；`credential_match=false` 或 `key_mismatch` 时先查账号与选择器，不要改内核。
- 可选验证：`redwood_fpdec --offline-decrypt` 另产明文给 TrollStore；这不属于原生 App Store 路径的必需验收，单独记录。

### 8.4 回滚

- 内核：启动参数 `hakios_fp_pager=0` 先关；仍异常则回退内核镜像，保留数据卷。
- 用户态：撤掉 `libredwood26_fp.dylib` 注入与对应 label；删除 `/private/var/hakios/fairplay` 只会让已装加密应用无法启动，不影响系统启动。
- 全程保留阶段 1 与阶段 2 各自可独立回退的构建变体。

## 9. 总体验收清单

| 层 | 检查点 | 通过条件 |
|---|---|---|
| 启动 | 重启后亮屏、解锁、Wi-Fi、基带 | 与改动前一致；无新增 panic 与启动卡死 |
| 身份 | 设置登录 Apple ID、二次验证 | 成功；无持续 `-8004`/`-8025`/`401` 风暴 |
| 账号链 | `redwood_anisetted`、`cloudd`、`accountsd`、`akd` | 存活且稳态；云盘/备忘录可见 |
| FPFS | `bird`、`fileproviderd`、Mobile Documents | fsctl 不报 ENOTTY/EOPNOTSUPP；placeholder 可下载；重启保持 |
| APNs | `apsd` 连接与 Token | 5223 Established；aps.db 有 Token 与 Topic；二次验证推送到达 |
| FairPlay | `/dev/hakios_fp` 与 `redwood_fpdec` | 免费应用下载、启动、重启后启动均成功 |
| 回归 | GPU、基带、Wi-Fi 原有测试 | 原有 K90 验收项不回退 |
| 可回滚 | 各阶段开关 | 单阶段关闭后设备仍能启动 |

## 10. 风险、未决项与许可

- `keybagd` 仍在 DENY，Keychain 保护类是账号链最可能先暴露的阻塞点；先用注入库的 `akpu→cku` 映射顶住，失败再评估放行。
- `cloudd` 在 K90 旧记录里撞过 Persona 问题；NX 注入库带双 Persona 归一化，但旧问题是否被它完整覆盖要在阶段 1 单独确认。
- K90 APFS 的 clonefile 没有 CoW，dataless 克隆与目录统计是新代码；这部分风险高于用户态搬运，不要和内核 pager 同轮修改。
- K90 内核 patch 较多，`vm-apple-protect-decrypt-err` 与 pager 驱动的 rebase 可能冲突；先做纯内核构建与启动回归，再上真机解密。
- 一次性 macOS 环境（APNs p12 签发、`credential.bin` 提取、可选 NAC）仍是外部依赖；运行期独立不等于初始化独立。
- 上游 README 自报完成度较高且注明部分文档由 AI 协助撰写；NX 上的成功率不直接等于 K90 结果。K90 这边每条结论都要有本机日志或读数。
- 非 ADP 是硬边界；账号设备列表将出现 macOS 软件身份，不是真 iPhone。苹果服务端后续策略变化可能让整条链失效，需保持与上游同步。
- 许可证：NX 仓库为 MPL-2.0，`hakios_fairplay.c` 为 MIT；搬运时保留文件头与许可证声明，`apple-auth`、MbedTLS 按各自上游许可证随附声明。

## 11. 参考来源

- NX789J 上游源码与 v76：`https://github.com/GIT-LINCC/nx789j-hakios-ios26`（`2399474`）。
- NX 账号与 APNs 指南：`docs/icloud_apns_guide.md`（上游）；FairPlay 指南：`docs/fairplay_appstore_guide.md`（上游）；APNs 签发脚本：`scripts/apns/`；凭据套件：`scripts/fairplay/`。
- 本仓库既有分析：[NX789J APNs 方案与 K90 移植边界](../analysis/2026-12-11-nx789j-apns.md)、[K90 自定义应用商店备选方案](../analysis/2026-12-11-appstore-alternative.md)。
- K90 构建入口：`hackios-xnu-kernel/README.md`、`hackios-xnu-userland/README.md`、`tools/k90auto/package.py`、`hackios-xnu-userland/userland/build.sh`、`hackios-xnu-userland/userland/mkjobs.py`。
