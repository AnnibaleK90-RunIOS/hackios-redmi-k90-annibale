# K90-NewGPU：按 NX789J 四层模型重建 GPU 栈（2026-12-21）

本批在顶层仓库、内核子模块与用户态子模块各自新建 `K90-NewGPU` 分支，起点为最新基带修复提交（顶层 `3a3e6a8`、内核 `bf264d0`、用户态 `5159fff`），按 [GPU 栈实施指南](../plan/2026-12-19-gpu-nx789j-align.md) 重新落一套 K90 GPU 方案，不整份迁入 NX 的 `redwood_adreno.c`/`RedwoodGPU.cpp` 或板级常量。

## 1. 内核层（AnnibaleGPU）

- `0x7c` `memoryBuffer()` 取消 `gpu_coherent=1` 门槛：默认写合并缓存下导入调用进程页，导入后在锁外一次性 `gpuPagesToMemory()` + `annibale_gpu_to_memory(NULL, 0)`；保留 `PROT_READ` 页的只读回退和二次映射只读标志。
- 引入内部 `GPU_BUFFER_HOST` 标记与 `GPU_SUBMIT_BO_TRACK (0x8000)` 提交标志：提交冲刷循环按标志区分 surface 追踪、只读宿主页（导入时已刷一次，永不重复刷）、可写宿主页和空闲宿主页；TRACK 的宿主/buffer 只保留 fence 跟踪与 surface 的 `MiniIOSurfaceDrawn` 标记，不做整块 `dc cvac`。
- `gemInfo(MSM_INFO_GET_FLAGS)` 隐藏内部宿主位；宿主缓冲不进入 `keep` 池；`memoryBuffer()` 成功路径记录 `seen`；`gGPUStat` 增加 `host_rw_flushed/host_ro_skipped/host_track_skipped` 并接入五秒遥测行 `host-cache/sub`。
- `surfaceBuffer()` 按 `round_page_64(allocSize + 4*rowBytes) + PAGE_SIZE` 计算并上报 BO 大小，MiniIOSurface 的非包装表面内存分配同步补足四行越界与保护页，使 GPU SMMU 映射与客户端 `IOConnectMapMemory64` 映射都覆盖该长度；保留原有 backing/子范围语义。
- 服务类新增 `RedwoodGPU` 父类，`AnnibaleGPU` 派生自它，使 NX 二进制 `IOServiceMatching("RedwoodGPU")` 与 K90 现有 `AnnibaleGPU` 客户端同时通过 `metaCast()` 命中，不增加第二套服务实例。
- `IOAcceleratorES` 在 `metal=1` 下默认发布的插件属性改为 `MetalPluginName=RedwoodMetal`、`MetalPluginClassName=NativeAdrenoMetalDevice`；`AnnibaleMetal` 保留为可回退插件。

## 2. 用户态传输与 Turnip 层

- `tools/mesa/annibale-drm/annibale_drm.c` 新增 `tu_darwin_note_surface()`、`tu_darwin_touch_host()`、`annibale_drm_import_host()` 与 `annibale_drm_extra_bos()`：宿主地址先按已登记 IOSurface 范围匹配走 `0x7e`，否则在 `TU_DARWIN_HOST_IMPORT!=0` 时走 `0x7c`。
- 提交前把宿主与 surface handle 并入 `bos[]`，surface 固定 `READ|WRITE|0x8000`，选择性刷新下空闲宿主加 `0x8000`、活跃宿主去掉标志；`GEM_CLOSE` 同步清理宿主与 surface 句柄登记。
- `annibale_drm_map()` 校验 `IOConnectMapMemory64` 返回的长度必须覆盖 `bo->size`，短映射立即归还映射并返回 `MAP_FAILED`；`annibale_drm_unmap()` 忽略 `MAP_FAILED`/空指针。
- 新增 Mesa 26.2.5 补丁 `tools/mesa/rebase-26/0038-nx789j-turnip-host-transport.patch`：保留 K90 现有 msm/annibale-drm 路线（理由是不破坏 `rebase-26` 中 K90 已验证的 ir3/fd6 正确性与性能补丁，也不与 NX darwin KNL 并行生效）。
- 补丁补齐 `tu_knl.h`/`tu_knl.cc` 的 `bo_init_host` 钩子、`tu_device.cc` 的 `VK_EXT_external_memory_host` 导入与 `vkGetMemoryHostPointerPropertiesEXT`、`tu_image.cc` 的 host 导入专用分配豁免、`tu_knl_drm_msm.cc` 的 `msm_bo_init_host()`/额外 bos 提交。
- 补丁让 `msm_bo_finish()` 与 `tu_bo_unmap()` 在 Darwin 上用 `annibale_drm_unmap()` 释放 IOKit 映射（同时导出 `vkGetInstanceProcAddr`）。
- 本环境无法交叉编译 arm64e Turnip（缺少 theos SDK），补丁已在已应用全部现有 `rebase-26` 补丁的 Mesa 26.2.5 树上用 `patch --fuzz=0 --dry-run` 验证零拒绝。

## 3. Metal 前端与系统注册

- 新增 `userland/src/gfx/redwood_metal_plugin.plist`，`userland/build.sh` 在本地 `prebuilt-nx-v76/` 存在时把 `RedwoodMetal`、`libvulkan_freedreno.dylib`、`Info.plist`（以及 `NativeAdrenoMetal.clients`）装入 `/annibale/lib/RedwoodMetal.bundle/`，保留 `AnnibaleMetal.bundle` 编译与安装作为回退。
- `init_mount.inc` 增加 `/lib/RedwoodMetal.bundle` 到 `/System/Library/Extensions/RedwoodMetal.bundle` 的绑定挂载；`userland/build.sh` 的 system 镜像为 RedwoodMetal 增加条件符号链接。
- 前端切换默认走 `RedwoodMetal`/`NativeAdrenoMetalDevice`；需要回退自研 AIR 驱动时执行 `/annibale/bin/metal_props on AnnibaleMetal AnnibaleMetalDevice`（`metal_props` 无参数默认仍写回退组合，避免旧驱动测试作业口径变化）。

## 4. 宿主验证与待办

- 通过：`python3 tools/tests/test-annibale-gpu-lifetime.py`（4096/16384 页各 48 场景，含宿主导入、只读跳过、`0x8000`、surface 扩展映射）、`python3 tools/tests/test-annibale-gpu-lifetime.py --mutations`（27 项变异全检出）、`python3 tools/tests/test-annibale-gpu-dispatch.py`、`python3 tools/tests/test-iosurface-abi.py`、`python3 tools/mesa/tests/test-annibale-drm-nx-contract.py`（宿主与 IOKit 均为 ASan/UBSan 或 ASan 桩环境，宿主 LSan 以 `ASAN_OPTIONS=detect_leaks=0` 运行）。
- 待做：用带 theos SDK 的构建环境重编内核、`root.apfs`、Turnip（`TURNIP=1 REBASE=26 tools/mk-mesa.sh`）与 `RedwoodMetal.bundle`，在真机独立进程跑 `tu_probe`/`redwood-metal-primer` 与 `metal_props` 注册验收，并检查 `backboardd` 首帧提交、相机 YCbCr 与旋转场景。

## 5. 卡死复盘、首错快照与同步等待优化（2026-12-21 晚）

- 现场 `RBBM_INT=0 CP_GLOBAL=0x10000` 的 bit16 是 `CP_GLOBAL` 的 `SWFAULTBR`，不是硬件 SMMU 页错；原驱动把软件 `adreno8_memory_failed` 与三个地址空间 fault 状态 OR 后统一打印成 `SMMU fault`。现在 `adreno8_memory.c`/`adreno8_private.h`/`adreno8_hfi.c`/`annibale_gpu_dispatch.c` 分开报告 `software_failed` 与 `hardware_faults (gpu/gmu/secure)`，SMMU 只报原始 FSR/FAR/FSYNR/SCTLR/SGFSR。
- `adreno8_gpu.c` 的 `gpu_fail()` 与 `adreno8_gpu_hang_dump()` 会在故障窗口内做一次首错快照：RBBM/CP 全局状态、按 `CP_GLOBAL` pipe 位读取 `CP_INTERRUPT_STATUS_PIPE`/`CP_HW_FAULT_STATUS_PIPE`/`CP_PROTECT_STATUS_PIPE`/`CP_PIPE_STATUS_PIPE`/`CP_SQE_STATUS_PIPE`、SW/HW fault bit 解码、opcode/SQE_STAT、IB1/IB2 基址与 owner；GX 已关闭时也记录一行 `first fault ... GX=0` 及 SMMU 快照。测试覆盖 GX-off 不读 GPU 寄存器。
- BO 生命周期：`annibale_drm_extra_bos()` 改为只对当前提交已有 BO 打 `0x8000` 标志，不再从进程级注册表把其它线程/设备的 handle 追加进提交；kernel `submit` 严格校验所有 `bos[]`，缺失 handle 会 `submission rejected` 而不是静默跳过；`AnnibaleGPU.cpp`/`AnnibaleGPUMemory.inc` 增加 buffer `generation`、提交阶段 `why` 与 pid 日志。diag2 做了 80 轮 UI 压力（约 15 分钟），零缺失 BO、零拒绝、零 GPU fault。
- fence/sync 等待：旧 `drmSyncobjWait()` 以 100 µs 轮询 kernel `0x47`（遥测约 34k calls/4s，累计约 1.9 s/4s，`over before it began` 5 万+）。改为：
  - `fence_wait_slice()` 直接用 `mach_continuous_time()`（用户态经 `mach_timebase_info` 换算）构造 kernel 截止时间，避免 `CLOCK_UPTIME_RAW` 与含休眠时钟错位；kernel `millisecondsUntil()` 向上取整，短片不再被截成 0；
  - `fence_poll()` 走 `msm_wait_fence.flags bit0`，kernel `waitTimedFence()` 对 poll 强制 `patience=0` 且不计 `waitOver`；零超时等待在截止时间检查前先查 fence，保证 `vkGetFenceStatus`/`WAIT_PENDING` 语义；
  - `drmSyncobjWait()` 处理 WAIT_ANY 的辅助 fence 轮询与阻塞、错误传播（不再把硬错误吞成 bool）、`pthread_cond_timedwait` 使用 `CLOCK_REALTIME`；`submit_with_syncobjs()` 在 `submit_lock` 内完成 OUT syncobj 发布，避免新旧 fence 倒序覆盖；
  - 新增 Mesa `0040-nx789j-sync-wait-any-slices.patch`，把 `vk_sync.c` 的 `VK_SYNC_WAIT_ANY` 用户态忙等改为 1.05/2.05/4.05 ms 有界片阻塞等待并轮询辅助 sync；
  - `annibale_drm_extra_bos()` 默认不启用 selective 时跳过 host 注册表扫描。
- 性能验证（diag6/8 真机，手势压力）：`0x47` 约从 34k/4s 降到 1k–2k/4s；`m2v-complete` 线程采样从 2411/30005 ms 降到 273/30005 ms；手势期间 `MiniIOMobileFramebuffer` 约 102–105 帧/秒，120Hz 刷新配置下少量 late swap。`AnnibaleGPU` 仍显示约 200 次提交/秒、内核提交 ~0.3 ms/次。
- 回归记录：把 `drmSyncobjWait()` 的 `pthread_cond_timedwait` 误用 `CLOCK_MONOTONIC` 导致 `m2v-complete` 自旋、停在 Apple Logo；修正为 `CLOCK_REALTIME` 并补零超时 fence 查询后恢复桌面。曾试验把 `submit_bo_list` 原地传给 kernel（去掉提交前拷贝），diag7 首次 backboardd 帧出现 SMMU translation fault（FAR `0x5:0x36f000`、leaf PTE 0），已撤销该试验，回到拷贝路径；后续若复现将以首错快照定位。
- 最终验证（diag8/diag10）：diag8 完成 80 轮 UI/应用切换压力（约 15 分钟）零错误；diag10（加 host 扫描跳过与首错快照 GX-off 保护）完成 30 轮压力零错误，休眠后唤醒仍正常显示桌面，`AnnibaleGPU waits ... 0 over before they began`。

## 6. 120 Hz 显示路径与队列深度实验（2026-12-21 夜）

- DPU QSEED3LITE 缩放（`fb_dpu_scale=1`）作为实验参数开启：`getvar screen` 报告 1206×2622 stride 4864。
- 该参数下 `MiniIOMobileFramebuffer` 每帧 `in the driver` 从软件缩放的约 5.2 ms 降到约 1.65–1.8 ms，手势帧率由 104–106 fps 提到 109–110 fps，截图见 `out/newgpu-check/diag11-dpu-desktop.png`。
- 把它写入 `annibale_boot_defaults.h` 做 diag15 压力时 GPU fault 为 0，但 backboardd 出现 `ogl-context.cpp push_surface` 断言和 `userabort`；用更快组合手势在软件缩放的 diag10 上也复现同一 `SBRendererService no-device` 崩溃链，说明并非 DPU 独有。DPU 默认改动仍已撤回，最终稳定镜像保持软件缩放。
- 失败实验：`fb_threads=3` 时 driver 时间升到 2.3–4.2 ms、帧率降到 97–106 fps；`fb_pri=92` 出现 26 fps / 驱动 23 ms 级的严重抖动，均不采用。保持 `fb_threads=2`、默认优先级。
- 故障实验：`adreno8_inflight=8`（默认 4）在压力中触发首错快照：`GPU fault: RBBM_INT=0 CP_GLOBAL=0x20000 GX=1`、`pipe 2 SW=0x100`、`SW bit 8: OPCODEERROR`、`opcode=0x70970001`、IB1 BO（pid 30，read-only 0x14b7d9000+0x4000，fault offset 0）与 read-write BO 0x14b7d7000+0x20000；SMMU 三空间 `fsr=0x400` 但无 SMMU fault bits，`software_failed=1 hardware_faults=0`。现场保存为 `out/newgpu-check/diag13-cp-opcodeerror.log`。结论：inflight=8 当前不可用，保持默认 4。
- 现阶段的瓶颈：DPU 已把驱动绘制时间压低，`show()` 的 GPU 完成等待占约 5.6 ms/帧；日志显示充电时电池 42°C 触发温控上限，GPU 只跑 342 MHz。降低 GPU 等待需要继续优化 Metal2Vulkan/Turnip 渲染负载或验证更合理的散热/调度策略；在电池温度较低的负载下 GPU 可升到 1100 MHz（日志见过启动与空闲切换）。
- diag15（DPU 默认）压力日志保存为 `out/newgpu-check/diag15-stress.log`；diag10 快速组合手势复现日志为本地临时记录（确认 `SBRendererService no-device` → backboardd `push_surface` 断言/userabort）。尝试把 `SBRendererService` 加入 `libannibale-sbmetal-experiment` 注入并强制注册 Metal，但 SBRendererService 内注册失败（`requested backend mismatch`），未能消除崩溃；该实验改动已全部撤回，最终刷回稳定 diag10 镜像 `hackios-xnu-kernel/out/boot-a-ios-diag10-20261221.img`。后续需单独定位 SBRendererService 的 Vulkan/AIR 设备创建失败与 backboardd OGL transient surface 生命周期问题。

## 7. NX GPU 借用交接执行记录（2026-12-21 晚）

- 用户纠正：初始稳定基线是 `#06#` + 壁纸修复版本，启动镜像是 `hackios-xnu-kernel/out/boot-a-ios-newgpu3-20261221.img`，不是 diag10；设备已刷回该镜像。
- T121（scanout 共享 `useCount`）按交接文档落地并过宿主测试：`MiniIOSurfaceSetKernelUse` + `present()` + `drop_surfaces()` 配对，`test-iosurface-abi.py` 新增 useCount 用例通过。
- T121 真机失败：用 diag10 内核源码加 T121 构建的 `boot-a-ios-t121-20261221.img`，手势压力下 pid 39 的只读 IB1 触发 `GPU fault: RBBM_INT=0 CP_GLOBAL=0x20000`、`OPCODEERROR`、`opcode=0x70970001`，连续两次复现；对照“diag10 内核 + 同一份刚重建的干净 root”同一手势无 GPU fault。T121 已从工作树撤回，故障日志 `out/newgpu-check/t121-fault.log`，对照日志 `out/newgpu-check/diag10cleanroot-no-fault.log`。
- Primer 接线：`build.sh` 把 `prebuilt-nx-v76/redwood-metal-primer` 复制到 `/annibale/bin/redwood-metal-primer`；新增 `userland/com.redwood.metal-primer.plist`，通过 `PRIMER=1` 才加入 `EXTRA_JOBS`。`PRIMER=1` 的 primer1 镜像可启动，launchd 启动了 supervisor 和 isolated worker，worker 编译了多份 ir3 shader，GPU fault 计数为 0；但 worker 在 `native-metal-prime` 线程长时间 wait，日志未出现完成行，尚未达到默认启用条件。为保持 `newgpu3` 稳定基线，设备已刷回 `boot-a-ios-newgpu3-20261221.img`。
- Primer 定位结果：默认 `--delay=90`（`NATIVE_METAL_PRIME_YIELD=1`、`THERMAL=1`）的 worker 会在 `native-metal-prime` 线程长时间 wait；plist 改为 `--delay=5 --no-yield --fast` 后 primer2 镜像完成预热：`redwood-metal-primer: done ok ms=194691 restarts=0 crashes=0 jetsam=0 done=769 bad=4 mode=boot`，GPU fault 计数为 0，日志保存 `out/newgpu-check/primer2.log`。primer 仍由 `PRIMER=1` 显式开启，待冷启动/切应用对比后再决定是否默认；设备已刷回 `boot-a-ios-newgpu3-20261221.img`。

## 8. 停用旧 AnnibaleMetal/AIR 与 sbmetal-experiment 的新构建（2026-12-21 晚）

- 构建代码已停用旧 Metal 路径：`package.py` 不再编译/打包 `libannibale-sbmetal-experiment.dylib`、`libannibalemetal.dylib`、`AnnibaleMetal.bundle`、`libannibaleair.dylib`，`INJECT` 去掉 shim 与 `libannibale-metalcopyfix.dylib`，并移除 `ANNIBALE_SB_METAL` 环境变量写入；`build.sh` 去掉 AIR/AnnibaleMetal/metalcopyfix 的构建、拷贝与 `System/Library/Extensions/AnnibaleMetal.bundle` 符号链接；`compile_targets.py` 去掉 shim 与 AnnibaleMetal 构建目标；`init_mount.inc` 去掉 AnnibaleMetal 挂载点；`tools/release/build-all.sh` 不再执行 `build-air.py`。
- 新镜像：`hackios-xnu-kernel/out/boot-a-ios-noair-20261221.img`，sha256 `d77c7589cf04c4eeaa11bc0393d60cd08d03ad2053574e1eac7e0acb5faaffb8`；manifest 在 `out/newgpu-check/manifest-noair.json`，确认无旧文件变更、`inject.conf` 无 shim/metalcopyfix。
- 真机验证：启动后 `IOAcceleratorES: metal=1`、`redwood-metal: backboardd opened AdrenoMetal`；日志中 `sbmetal26` 与 `annibalemetal` 计数均为 0；6 轮手势压力后 `SpringBoard=30`、`backboardd=39` 未变，GPU fault/userabort 计数均为 0，`screen: 1156 2510 4624 bgra`。该轮完成后设备曾运行该镜像，最终状态见第 9 节。

## 9. 壁纸修复恢复与 primer 默认启用（2026-12-21 深夜）

- 恢复 `libannibale-metalcopyfix.dylib`：`compile_targets.py` 重新构建它，`build.sh` 复制进 root/lib，`package.py` 的 `INJECT` 重新加入 `MercuryPosterExtension`。全新 `noair` 镜像桌面壁纸颜色截图见 `out/newgpu-check/final-home.png`。
- `com.redwood.metal-primer.plist` 默认加入 `EXTRA_JOBS`，参数为 `--delay=5 --no-yield --fast`，程序路径 `/annibale/bin/redwood-metal-primer`；使用 `prebuilt-nx-v76/redwood-metal-primer`。自编译版本（NX 源码改 `/annibale` 路径）在 `MTLCreateSystemDefaultDevice()` 返回 nil，已从构建目标和工作树移除。
- 最终镜像 `hackios-xnu-kernel/out/boot-a-ios-fixprim-final-20261221.img`，sha256 `f2ff95470c5ae87810bd1cc9355caa8934b2bcafbf57583b3d78e20efe48ef7c`。真机启动后 primer 完成：`done ok ms=68074 restarts=0 crashes=0 jetsam=0 done=769 bad=4 mode=boot`；`no-device`、GPU fault、userabort 计数均为 0，`sbmetal26` 计数为 0，`libannibale-metalcopyfix` 注入生效，设备当前运行该镜像。
