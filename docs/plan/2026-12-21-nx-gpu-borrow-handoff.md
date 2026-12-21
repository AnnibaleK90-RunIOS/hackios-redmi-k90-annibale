# 从红魔 NX789J 借用 GPU 改动的交接（2026-12-21）

给主会话直接采用。所有改动均为候选，尚未在 K90 上编译/实测；建议在稳定 `diag10` 基线上单变量推进，不要和 DPU、SBRendererService 的实验混在一起。

来源：红魔 NX789J 仓库 `GIT-LINCC/nx789j-hakios-ios26` 的本地快照（与远端 HEAD 对齐 `2399474`，2026-12-13，v76）；下文红魔文件路径均相对该仓库根。

## 1. 结论

1. **Mesa 基线**：K90 的 `mesa-26.2.5` 比红魔的基线 commit `85fda3b` 新，但红魔的 g 系列里有一部分是对着主线 cherry-pick 的、比 26.2.5 还新的改动。正确顺序是先把 K90 的 Mesa 从 26.2.5 升到 26.3.x 或当前主线，升级后只从红魔挑出主线尚未包含/红魔独有的补丁，不要往 26.2.5 硬搬六月基线的 Turnip 补丁。
2. 内核侧可借的小改动：**scanout 共享 `useCount` 计数**（T121），改动小、直接补防撕裂缺口。
3. 显示侧可借的大文件：**10-bit YUV 合成与扫描输出**（`MiniFramebufferYuv.inc`），整文件替换并适配调用点。
4. 用户态接线：把 `redwood-metal-primer` 和 launchd plist 装进 K90 root，开机预热着色器缓存；二进制已在 `prebuilt-nx-v76/`，只是没装。
5. 不要搬的：红魔的 `redwood_adreno.c` bring-up、P1–P6 前端补丁、T121 用户态同步、g9/g10 同步等待、G2 选择性冲刷、触控温控逻辑——这些 K90 现有实现/预置 v76 二进制已经包含或属于红魔私有接线。

## 2. Mesa 版本与升级路线

已核对的事实：

| 项目 | 日期 | 说明 |
|---|---|---|
| 红魔基线 commit `85fda3b` | 2026-06-30 | Mesa 主线提交，不是版本号 |
| K90 `mesa-26.2.5` tag | 2026-10-14 | 26.2 分支的 bug fix 发布；compare 显示 `85fda3b` 是它的祖先，中间有 1842 个提交 |
| `mesa-26.3.0` tag | 2026-11-09 | 已包含 `lrz_fc_full_size`（红魔 g18 的同类改动） |
| 主线 `ae269c12` | 2026-12-09 | 红魔 g26 注释引用的上游提交，晚于 26.2.5 和 26.3.0 |
| 主线 `samples_accum` | 26.3.0 之后 | 红魔 g20 的同类改动；26.3.0 代码中尚无，主线已有 |

动作：

- 保持红魔源码树与 K90 现有 Mesa 源码树原样不动，先备份当前可用的 26.2.5 产物。
- 用 `hackios-xnu-userland/tools/mk-mesa.sh` 的 `VERSION` / `SHA256` / `REBASE=26` 入口试 26.3.x 或当前主线（该脚本已参数化版本，见文件头注释）。
- 升级时重新验证，而不是整套照打。
- `hackios-xnu-userland/tools/mesa/rebase-26/README.md` 第 3 条说明 `0001`/`0002`（upstream `2ee0a5e6`、`779cdb8e`）只在 26.3-branchpoint 之后才有，26.3.x 基线上可去掉。
- 11 份公用 `tools/mesa/*.patch`、`0003-restore-osmesa.patch`、`0003b-darwin-26.x-adaptations.patch`、`0004-turnip-msm-darwin.patch`、`0005`–`0039` 逐一过 `--fuzz=0`，冲突处按 26.3 新 API 调整；`0040` 的 `vk_sync.c` WAIT_ANY 片等待先确认新版是否已有等价实现。
- 补齐 `tools/mesa/annibale-drm` 与 `tools/mesa/air`，保持 Darwin 链接补丁（`0039`）。
- 升级后的回归：`tools/mesa/tests/test-annibale-drm-nx-contract.py`、`test-ir3-uclz.py`、`test-fd-bo-cache-reuse.py`、`test-fd-bo-cache-reuse.py --mutations`；真机跑 `tu_probe`、`redwood-metal-primer`；检查 backboardd 首帧、相机 YCbCr、旋转和 120Hz 呈现。
- 升级后再评估红魔 g 系列（见第 6 节），不要先搬。

## 3. 内核 scanout 共享 useCount（优先，小改动）

现状：K90 的 `MiniIOSurfaceCopy()` 只维护内核 `holders`，没有修改共享 `useCount[0]`；`IOSurfaceIsInUse()` 在显示线程拷贝面板期间可能返回 false。红魔在 `patches/xnu-12377/added/iokit/Kernel/MiniIOSurface.cpp` 实现了 `MiniIOSurfaceSetKernelUse()`，并在 present/show 期间成对 `+1/-1`。

移植到 K90：

- 在 `hackios-xnu-kernel/xnu/files/iokit/Kernel/MiniIOSurface.cpp` 加入红魔同名函数（逻辑照抄：持 `gSurfaceLock`，delta > 0 或 `useCount[0] != 0` 时更新 `useCount[0]`，有 `kbase` 时以 `__ATOMIC_RELEASE` 写回 `shared()->useCount`，其上 32 位是 `useCount[1]`）。
- 在 `hackios-xnu-kernel/xnu/files/iokit/Kernel/MiniIOSurface.h` 靠近 `MiniIOSurfaceCopy` / `MiniIOSurfaceDrop` 的声明处补 `void MiniIOSurfaceSetKernelUse(MiniIOSurface * s, int delta);`。
- 在 `hackios-xnu-kernel/xnu/files/iokit/Kernel/MiniIOMobileFramebuffer.cpp::present()`（约 690 行）中，`fSwapSurfaces[slot][layer] = sid != 0 ? MiniIOSurfaceCopy(sid) : NULL;` 之后，对非空表面调用 `MiniIOSurfaceSetKernelUse(surface, 1)`。
- 在 `hackios-xnu-kernel/xnu/files/iokit/Kernel/MiniFramebufferPacing.inc::drop_surfaces()`（约 90 行）里，`MiniIOSurfaceDrop(surfaces[layer])` 之前调用 `MiniIOSurfaceSetKernelUse(surfaces[layer], -1)`。所有正常、丢弃、settle 复用路径都经过这个 helper，配对集中，不需要散落改动。
- 验收：扩展 `hackios-xnu-kernel/tools/tests/test-iosurface-abi.py` 检查共享 `useCount` 的增减与 release 语义；重编内核/root 后跑 UI 压力，观察截图无撕裂、无 `submission rejected` / GPU fault。通过后再决定是否默认开启。

注意：`MiniIOSurfaceSetKernelUse` 会拿 `gSurfaceLock`，而 `present()` 持 `fSwapLock`。红魔也是这个锁顺序，K90 落地时检查没有反向持锁路径。

## 4. 10-bit YUV 合成与扫描输出

文件：红魔 `patches/xnu-12377/added/iokit/Kernel/MiniFramebufferYuv.inc`（1065 行）对 K90 的 `hackios-xnu-kernel/xnu/files/iokit/Kernel/MiniFramebufferYuv.inc`（514 行）。

红魔版新增：

- `'x420'` / `'xf20'` 10-bit MSB-aligned 双平面 YUV（`wide` 标志）；
- `fbIsBiplanarYuv420(format, planeCount, &wide, &full)` 取代旧 `fbIsBiplanarYuv8()`；
- 有理数 Bresenham DDA 缩放，每像素零 `sdiv`，缓存色度列；
- 单趟 `srcOver` 混合 + 64 位流式写回，避免 WC 回读和 `DC ZVA`。

移植方式：整文件替换 K90 的 `MiniFramebufferYuv.inc`，然后按编译错误改调用侧。K90 的 `MiniIOMobileFramebuffer.cpp` 第 613 行 `#include "MiniFramebufferYuv.inc"`，旧 `fbIsBiplanarYuv8` 出现在该文件 300/475 行附近（实际是 inc 内 26/300/475，由 cpp 包含），替换后把调用改为新签名并把 `wide/full` 传给缩放/扫描路径。确认 K90 版里没有依赖红魔独有的 `fb_*` 字段或函数（目前对比只发现 8-bit/10-bit 相关差异）。

验收：用 420v/420f/x420/xf20 四类源（含 HDR 视频 + 相机预览）截图对比，确认颜色、范围、缩放、叠加层都正确，再测一次视频播放帧率。

## 5. primer 安装（低风险接线）

`redwood-metal-primer` 已在 `hackios-xnu-userland/prebuilt-nx-v76/redwood-metal-primer`，但 `hackios-xnu-userland/userland/build.sh` 的 RedwoodMetal bundle 拷贝段只复制了 `RedwoodMetal`、`libvulkan_freedreno.dylib`、`NativeAdrenoMetal.clients`，没复制 primer，也没 plist。

红魔的 `userland/com.redwood.metal-primer.plist` 是 `RunAtLoad`、`Background`、512 MB jetsam、`ThrottleInterval 30`、`UserName mobile`，程序路径 `/redwood/bin/redwood-metal-primer`，日志 `/private/var/tmp/redwood_metal_primer.log`。

K90 需要做：

- 在 `hackios-xnu-userland/userland/build.sh` 中把 `redwood-metal-primer` 复制进 K90 root 的可执行路径（K90 现有二进制多在 `/annibale/bin`，按现有 root 布局选目录，不要硬套 `/redwood/bin`）；
- 加一份 launchd plist 到 `root/LaunchDaemons/`（参照红魔参数，改 `ProgramArguments` 路径）；若 K90 的 launchd job 列表由 `JOBS`/`IOS_JOBS` 或 `root/LaunchDaemons` 扫描决定，确认会被加载；
- 真机查看 `redwood_metal_primer.log`，对比冷启动首帧/切应用卡顿；若它早于 RedwoodMetal 设备就绪退出，按现有启动顺序延后或交给 rc 启动。

## 6. Mesa 升级后再评估的 Turnip 补丁

来源红魔 `patches/gpu2/`。这些补丁基于 `85fda3b`，不能原样打到 26.2.5；升级到 26.3.x/主线后按文件名顺序试，单补丁 A/B。

- `g18-v58-turnip-a8xx-lrz-fc.patch`：LRZ fast-clear 超 flag RAM 的字段；26.3.0 已有 `lrz_fc_full_size`，升级后先确认是否还需要。
- `g20-v58-turnip-a8xx-preempt-zpass-cf.patch`：`samples_accum` 与 zpass 抢占清零；主线已有 `samples_accum`，26.3.0 没有。
- `g26-v59-turnip-a830-waves32-ldga.patch`：A830 32-waves/LDGA 调度；引用上游 `ae269c12`（2026-12-09），主线比 26.3.0 新，若目标就是当前主线先查是否已合入。
- `g17-v58-turnip-a8xx-subpass-fdl64.patch`、`g19`、`g23`、`g25`：分别在升级后按冲突和实测决定。
- `g27` 的 `tex_line_offset * 8` 已在 K90 26.2.5 中，不用拿；`g24` IO-coherency 与 K90 启动参数 `gpu_coherent=1` 及 Turnip 内置 `has_cached_coherent_memory` 路径重复，不用拿。

验收指标沿用主会话现在的口径：`0x47` 调用量、`m2v-complete` 线程 CPU、`MiniIOMobileFramebuffer` 帧间隔/P95/P99、`present` late swap、GPU fault/SMMU 计数。当前真机瓶颈之一是充电 42°C 时 GPU 被温控限到 342 MHz（主会话已有记录），评估 Turnip 改动时注意对比同温区数据，不要用放宽温控换帧率。

## 7. 明确不要搬的

- 红魔内核 `redwood_adreno.c` 的上电/时钟/GMU/TrustZone 常量：K90 已有自己的 `bsd/dev/adreno8/*` 与 `annibale_gpu_dispatch.c` bring-up。
- 红魔 P1–P6 前端修复、T121 用户态 backboardd 同步呈现、g9/g10 同步等待、P2 surface use count：K90 预置的 v76 `RedwoodMetal` 二进制已包含这些用户态修复。
- G2 的选择性 `RW_HOST` 冲刷：K90 `annibale_drm.c` 已导出 `tu_darwin_touch_host`，预置插件里有 `TU_DARWIN_HOST_SELECTIVE` 挂钩，内核侧 `0x8000`/只读跳过也已有。
- 红魔 `hakios_dada_cpu.c` 触控 GPU/CPU boost 与温控表：K90 的 `adreno8_hfi.c` 已有自己的 touch boost/温控逻辑。
