# K90 通话听筒路由实现与验收（2026-12-23）

## 1. 现象

K90 运行 HackiOS（iOS 26.6.2 / 23G90）时，普通语音通话只能使用扬声器外放，通话界面无法切到听筒，也无法关闭扬声器。媒体播放与拨号按键音正常，蓝牙与有线耳机场景不受影响。

## 2. 根因

用户态 HAL 插件只注册了 `Speaker`、`Hawking`、`Actuator`、`Codec` 四个设备，没有向 VirtualAudio 提供内建听筒端口。AID8023 的 VirtualAudio 设备工厂按 UID 识别内置换能器，其中包含 `Device_Receiver_Aspen`，期望存在 UID 为 `Receiver` 的输出设备。缺失该设备时，通话路由表里只有 Speaker，系统没有第二个可选输出。

内核侧功放驱动把听筒/扬声器切换脚 GPIO67 固定拉低，并在上电时同时启动顶部 `RCV`（0x36，TDM slot 0）与底部 `SPK`（0x34，TDM slot 1）两颗 TFA986x，硬件始终停在扬声器通路。

## 3. 实现

内核在 [annibale_audio.h](../../hackios-xnu-kernel/xnu/files/bsd/sys/annibale_audio.h) 增加 `ANNIBALE_AUDIO_SET_ROUTE` ioctl 以及扬声器/听筒两个路由值，由 `annibale_audio.c` 校验并转给功放驱动。`annibale_audio_amp.c` 保存当前路由：听筒模式把 GPIO67 拉高，只启动顶部 `RCV` 功放并让底部功放保持下电；扬声器模式恢复两颗同时启动。播放中切换路由时先下电再按新路由上电，音量与静音状态按当前路由作用到对应功放。

用户态在 [audio_plugin.c](../../hackios-xnu-userland/userland/src/services/audio_plugin.c) 增加 UID 为 `Receiver` 的输出设备，双声道输出流、终端类型 `rcvr`，并提供音量与静音控制。插件在写 `Speaker` 或 `Receiver` 的输出流前，通过 `/dev/annibale-audio` 的 `ANNIBALE_AUDIO_SET_ROUTE` 下发路由与对应音量；同 [annibale_audio.h](../../hackios-xnu-userland/userland/src/services/annibale_audio.h) 同步常量定义。宿主测试 [test-audio-plugin.py](../../hackios-xnu-userland/tools/tests/test-audio-plugin.py) 覆盖 Receiver 设备注册、路由下发与音量静音状态。

开发过程中曾尝试在 `Codec` 设备上增加 element 3 输出，VirtualAudio 未按预期建立听筒端口，并导致通话完全无声。该方案已整体撤回，最终实现与 iPhone 原生拓扑一致：听筒是独立的 `Receiver` 设备。

## 4. 真机验收

mac-build 构建通过（`KERNEL_RC=0`、`USERLAND_RC=0`、`PACKAGE_RC=0`），镜像 `boot-ios-audiorx2.img`（100663296 字节，sha256 `70c01b5b62ba79626397fb7b84c705bfd8c212860cbb539753c7990e9a7ef937`）刷入 `boot_b`。

真机测试确认：普通电话接通后默认走听筒，通话中扬声器可来回切换，媒体声音与拨号音正常。开机内核日志中 `smart amplifier route: receiver` 与 `speaker` 各出现 3 次且全部 `ok=1`；听筒路由只出现顶部 `TFA986x ch0 (0x36)` 启动记录，扬声器路由顶部与底部同时启动；麦克风无短读，播放端 `0 frames not taken`，没有 `startup failed`、`powerdown failed` 或 HAL 未知属性查询。

## 5. 遗留与小项

听筒路由的功放上下电日志仍按扬声器格式打印底部地址，实际底部功放未启动，属于纯文案问题。听筒目前复用现成的立体声 PCM 与 slot 0 通路，尚未单独建立听筒调音图，后续如有音质需求可按同一路由机制增加专用处理链。
