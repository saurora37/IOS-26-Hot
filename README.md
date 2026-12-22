# IOS-26-Hot · raphael

[![XNU Kernel CI](https://github.com/saurora37/IOS-26-Hot/actions/workflows/xnu.yml/badge.svg)](https://github.com/saurora37/IOS-26-Hot/actions/workflows/xnu.yml)
[![iOS Userland CI](https://github.com/saurora37/IOS-26-Hot/actions/workflows/userland.yml/badge.svg)](https://github.com/saurora37/IOS-26-Hot/actions/workflows/userland.yml)

**把 Apple iOS 26.5.2（`23F84`，Liquid Glass，`arm64e`）移植到 Redmi K20 Pro 尊享版（`raphael`，Qualcomm SM8150-AC / 骁龙 855+，Adreno 640）的工作仓与 CI 源仓。**

本仓 fork 自上游 [`nithinyadavamaraboina-online/IOS-26-Hot`](https://github.com/nithinyadavamaraboina-online/IOS-26-Hot)（上游目标机型为 Realme X2 Pro `RMX1931` 与 Pixel 4 `flame`）。

- **默认分支 `master`**：上游 IOS-26-Hot 基线（RMX1931 / flame，`xnu/patches-26/` 0003..0152，共 151 个文件）。
- **`ci/0342-audio` 分支**：raphael 的全部开发改动（内核补丁 `0325..0355`、ADSP/音频、摄像头用户态、Turnip 等）与专用 CI workflow。
- 进展文档与归档补丁主仓：[`saurora37/IOS-26-Hot-raphael`](https://github.com/saurora37/IOS-26-Hot-raphael)（`README.md`、`docs/AUDIO.md`、`docs/GPU.md`、`docs/CAMERA.md`、`docs/BRINGUP.md`）。

> [!CAUTION]
> 实验性研究移植，不是可日常使用的手机系统。当前 raphael 支线仍只用 `fastboot boot` RAM 启动（不刷机），根为 HFSX 镜像；不要修改或重锁 `abl` / `xbl` / `tz` / `modem` / `persist` 等分区，也不要把任何 Apple 系统文件（IPSW、根镜像、dyld shared cache、固件）提交进本仓库。

---

## 当前状态（2026-12-22）

设备：`raphael`（Redmi K20 Pro 尊享版，SM8150-AC）+ iOS 26.5.2（23F84）`arm64e` 用户态（iPhone 11 Pro / `D421AP`）+ `xnu-12377.121.6`（Darwin 25.5.0）+ 16K 页 + HFSX 根 + `flamereboot` 看门狗。

### 功能状态

| 方向 | 状态 | 最新证据 / 关键版本 | 待做 |
|---|---|---|---|
| 内核 / 启动 / 基础 | ✅ | XNU 12377.121.6；8 核 Kryo 485、AMP E/P、OSM DVFS（idle cap 1036/1286/1497 MHz）、UFS（`darwin` 卷）、RPMh/SPMI/PMIC/RTC/电源键；`fastboot boot` RAM 启动 | 三系统菜单未验证 |
| 显示 / 触摸 | ✅ | 三星 AMS639RQ08（ea8076 cmd mode）1080×2340 AMOLED，60Hz；`rmxhaptic=0`；Goodix GT9886/GT9889（`raphael_touch.c`）+ SweetHID；逻辑画布 1125×2340 → 1080×2340 缩放；GPU staging 双缓冲呈现 18–52 fps | 60 fps 未稳；`backboardd ogl-context.cpp:1186 push_surface` 断言未修 |
| 音频 | ✅ 收口 | TFA9874 外放；`AudioQueue → VirtualAudio.plugin + HotAudio.driver → /tmp/hot-audio.shm + /dev/hakios-audio → adspd(Q6ASM/Q6ADM/Q6AFE) → QUATERNARY_MI2S SD0 → TFA9874`；破音根因 = CoreAudio 零时间戳周期 16384 帧 → `TIMESTAMP_PERIOD=1024` 修复；shim-264 clean 用户实机确认正常 | 后续合入必须保留 `TIMESTAMP_PERIOD=1024` |
| 摄像头（后置 IMX586） | 🟢 预览打通 | 内核 `/dev/hakios-camera`（IMX586 RAW10，常驻会话 0347/0349）；iOS 26.5.2 CMCapture 适配（`verifyAll` 全进程旁路 + `sourceStart`/`graphFinish` errorcode 修复，`libhakios.media.dylib` `camera-userland-71`）；**shim-325 clean log（3154 行）：Camera.app 后置预览连续 180s，PrimaryScaler 2212×1660 + SecondaryScaler 1504×1128 各 900 帧，935+ 帧，9.68→5.90 fps，0 崩溃** | 拍照快门/JPEG 落盘、fps 优化、前摄/色彩/镜头切换、第三方无预览会话 |
| GPU / Metal（HotMetal2） | 🟡 重大进展 | `HotMetal2.bundle`（NativeBridgeMetalFrontend + metal2vulkan + Mesa Turnip，Adreno 640 @675 MHz）；0330 pool 1008 MB + best-fit；0332 staging、0333 双缓冲、0334 修复；0348 修 staging dcache flush 白噪点带；**Turnip 0110 BO-finish 持锁清 BO（固定 UniXNU `cd1b9757` + Mesa `85fda3b3`，`turnip-fix-10`）→ shim-268 / log268 180s：`smmu fsr=0、fence wait=0、DeviceLost=0、fault-diag=0、commandBuffer refused=0、buffer refused=0`，662 submits/5s、GPU busy 27%** | stay 版 `shim-268-turnip-bolock-stay.img` 交互长测；`push_surface` 断言；60 fps 优化 |
| Wi-Fi | 🟡 部分 | WCN3990 + `wland`/rmtfs/pd-mapper/TFTP 固件（用户态）；WPA2 关联 + DHCP 曾通（shim-94）；0341 `rh_lock_wait()` 修 `btbridge/wland` 并发 RPMH 锁 EBUSY | UI 扫描曾 0 结果；长期稳定性 |
| 蓝牙 | 🟡 部分 | `btbridge`（WCN3990 HCI 桥 + IBS 唤醒）+ `libbtvirt` 虚拟 HCI transport；run167 后 `bluetoothd` 零崩溃、HCI 初始化完成、14 轮命令/响应正常 | 设置页开关/地址/搜索 UI 验收 |
| 电池 | 🟡 部分 | PM8150B FG（0330），`SWEET BATTERY` 读数；充电输入识别 | 完整充放电管理/显示待确认 |
| 系统 App / 桌面 | ✅ | 0328 `SWEET BLOB` 注入 50 个系统 App + lsd 重建 csstore；修 migration `LastSystemVersion=23F84` 跳过更新界面 | 取决于镜像 cmdline 是否保留 blob 参数 |
| 基带 / 移动数据 / 通话 | ❌ | 基带/持久分区与固件已提取；MPSS/rmtfs 仅尝试 | 全部未通 |
| 振动 / rdar | ❌ | PM8150B ERM 与 `/dev/hakios-haptic` 未接 | 红条/触觉未通 |
| 壁纸 / HEIC | ⏳ | `heic_probe` 已打入 shim-250/251 | 未实机跑 |

> `ci/0342-audio` 分支上另有 0352–0355 前摄补丁（S5K3T2 探测/冷捕/常驻会话 + DRV8846 电机恢复，`cam_front_probe`/`cam_front_motor`），尚未见实机验收登记。

### 关键里程碑

1. **显示/触摸**：ABL 留 SDE 管线；`rmxhaptic=0`；Goodix 触摸；CPU present（`sweetfb_nogpu=1`）→ GPU staging 双缓冲。
2. **音频**（2026-12-21）：`TIMESTAMP_PERIOD=1024` 修破音，shim-264 用户实机确认正常。
3. **摄像头 iOS 26 用户态**（2026-12-22）：`camera-userland-71` + shim-325，Camera.app 后置预览 180s 稳定出帧。
4. **GPU SMMU fault**（2026-12-21）：Turnip 0110 BO-finish 锁修复 + 固定基线重编，shim-268 180s 运行零 fault / DeviceLost。

---

## 架构

```
fastboot boot shim.img（RAM 启动，boot 分区 64 MiB）
  └── shim（bare-metal）：保留 ABL splash / SDE 管线，解包 SWEETXNU payload（XNU + ADT + GPU 固件 + cmdline）
        ▼
XNU 12377.121.6（xnu/patches-26/0003..0355）
  ├── 内置驱动：UFSHCI、SweetFramebuffer（ABL 面板/SDE）、Adreno 640（/dev/sweet_gpu + /dev/pmem）、
  │   raphael_touch（Goodix）+ SweetHID、PM8150B FG、RPMh/SPMI/RTC、sweet_cpufreq（OSM DVFS）、
  │   raphael 相机（IMX586 / S5K3T2，/dev/hakios-camera）
  └── arm64e / PAC：de-pac-arm64e.py 离线剥离 + locore.s EL1 快路径（~35 周期）+ sleh.c 模拟器
        ▼
iOS 26.5.2 (23F84) arm64e 用户态（iPhone 11 Pro D421AP）+ overlay
  ├── HotMetal2.bundle（metal2vulkan + Turnip 0110 dylib）
  ├── adspd + HotAudio（TFA9874 / Q6AFE/Q6ADM/Q6ASM）
  ├── libhakios.media.dylib（CMCapture 26.5.2 适配）
  └── wland / btbridge + libbtvirt
```

---

## 目录结构

| 路径 | 说明 |
|---|---|
| `xnu/patches-26/` | XNU 补丁序列：上游 `0003..0152`；raphael `0325..0355`（显示缩放 0336、GPU split-blit 0339、high pool 0340、RPMH 锁 0341、音频 0342、相机 0342–0349、GPU fault 诊断 0350、stage 全行 0351、前摄 0352–0355 等；以 `ci/0342-audio` 为准） |
| `shim/` | bare-metal shim（上游 `build-rmx1931.sh`） |
| `tools/` | 主机侧工具（ADT/payload、Turnip 构建等） |
| `phone/adsp/`、`phone/audio/` | ADSP/音频用户态与 `0342-audio*.patch.b64` 补丁、`build.sh`（含 `ts1024`） |
| `phone/camera/` | iOS 26.5.2 CMCapture 适配（`inject_media`、`srcstartfix` 等）与 `build.sh` → `libhakios.media.dylib` |
| `phone/turnip/`、`phone/gpu/`、`phone/metal2/` | Turnip 补丁（`0100-sweet-fetch-gmem-min-draws.patch` 等）与 HotMetal2 |
| `phone/wifi/`、`phone/cellular/`、`phone/store/`、`phone/auth/` | 上游用户态（RMX1931/flame 路线，raphael 暂未启用） |
| `.github/workflows/` | `xnu.yml`、`userland.yml`（上游）；`ci/0342-audio` 新增 `audio-ci.yml`、`camera-userland.yml`、`turnip-fix.yml` / `turnip-fix-arm.yml` |

---

## CI 与产物（`ci/0342-audio`）

| Workflow | 触发 | 产物 |
|---|---|---|
| `xnu.yml` | push `xnu/patches-26/**` 或手动（`macos-15`） | `kernel.development.sweet` |
| `audio-ci.yml` | `phone/adsp/**`、`phone/audio/**` | release `audio-0342-ci`：`adspd`、`HotAudio.driver` 等 |
| `camera-userland.yml` | `phone/camera/**`（runner `macos-15-intel`） | release `camera-userland-<run>`：`libhakios.media.dylib`（当前 `camera-userland-71`，177,856 B，md5 `4987b63214990ddbe4c27a21727a751a`） |
| `turnip-fix.yml` | 手动（runner `macos-15-intel`，预编译 glslang 16.7.0） | release `turnip-fix-<run>`：`libvulkan_freedreno.dylib`（固定 UniXNU `cd1b9757` + Mesa `85fda3b3` + 0110 BO-finish 补丁；run #10 = `turnip-fix-10`，sha1 `1B31F815E9FE7948BE0E07E0BA8280534DF9DD79`） |

> Turnip 缓存 key 只含 UniXNU Oct 26 `cd1b9757`：不要假设 `userland.yml` 重编了 Turnip，Turnip 改动走 `turnip-fix.yml`。

---

## 已验证镜像（近期）

| 用途 | 镜像 | md5 / 说明 |
|---|---|---|
| 音频收口 | `shim-264-ts1024-clean-stay.img` / `-auto150.img` | `4f2977ad1f068f4b60f6bed7b1c8b680` / `541db9b7d41230921b5ce343ad0c74ef`；`TIMESTAMP_PERIOD=1024` |
| GPU SMMU 修复 | `shim-268-turnip-bolock-stay.img` / `-auto180.img` | `2d2efbb705b30ccd491e04b76235c8b4` / `703e432a6ee1f1e67ed56cc154368118`；log268 零 fault |
| 摄像头预览 | `shim-325-cleanlog-auto180.img` | `b30bcd24894e7d0fa8ecb81ea3a8c890`；`fetched325` 3154 行、935+ 帧 |

---

## 常用 boot-args

| boot-arg | 作用 |
|---|---|
| `flamereboot=NNN` | 看门狗，NNN 秒后自动重启回 fastboot（`0` 关闭） |
| `sweetpanelh=2340` | raphael 面板高度 |
| `rmxhaptic=0` | 禁用 RMX HAPTIC 探针（曾打断显示） |
| `sweetfb_nogpu=1` | CPU present 路径（`sweetfb_nogpu=0` 走 GPU staging） |
| `sweetgpuhigh=512` `sweetgpureserve=0` | GPU pool 高水位兜底 512 MB |
| `cam_session=1` | 后摄常驻会话 |

---

## 踩坑（摘要）

- 内核里不要自建 DSI 全量 reinit、`sweetfb_pinit=9`、用 `/dev/mem` 摸寄存器、手调 DSI PHY timing、写 `0x0AC BIT24`、单次 >256 B FIFO 命令、`sweetfb_gpustride=4320`、用 SPMI 回读 LCDB、拿 RDPM 当唯一判据。
- 音频：`TIMESTAMP_PERIOD` 不要回到 16384；TFA `0x22` 的 TDMSSIZE 语义见主仓 `docs/AUDIO.md`。
- 相机：`/System/Library/xpc/launchd.plist` 缓存才会让 launchd 跑自定义 job；`probe_fig_graph_finish` 第三参是 error code 不是 NSError；不要启用无 preview layer 的 CLI 相机会话（`FigCaptureVideoThumbnailSinkPipeline` 会抛 `Output can't be nil`）；日志文件要加 `.sweet-rm` 否则跨启动追加污染。
- Turnip：`if ! cmd` 会吞失败码，必须 `set +e; cmd; rc=$?; set -e`；Khronos zip 的 `glslangValidator` 是符号链接，`find -type f` 找不到；arm64 macOS runner 队列不可用，用 `macos-15-intel`。
- 镜像 overlay 体积 >~84 MB（>64 MiB overlay 上限）会秒回 fastboot。

---

## 相关链接

- 文档 / 归档补丁主仓：[`saurora37/IOS-26-Hot-raphael`](https://github.com/saurora37/IOS-26-Hot-raphael) —— [`docs/AUDIO.md`](https://github.com/saurora37/IOS-26-Hot-raphael/blob/main/docs/AUDIO.md)、[`docs/GPU.md`](https://github.com/saurora37/IOS-26-Hot-raphael/blob/main/docs/GPU.md)、[`docs/CAMERA.md`](https://github.com/saurora37/IOS-26-Hot-raphael/blob/main/docs/CAMERA.md)、[`docs/BRINGUP.md`](https://github.com/saurora37/IOS-26-Hot-raphael/blob/main/docs/BRINGUP.md)
- 上游：[`nithinyadavamaraboina-online/IOS-26-Hot`](https://github.com/nithinyadavamaraboina-online/IOS-26-Hot)
- 同源项目：ios-sweet（MIT）、UniXNU、metal2vulkan、Mesa Turnip、HackiOS

## Credits / License

- 本仓基于上游 `IOS-26-Hot`（MIT），沿用 xnu（APSL-2.0）、ios-sweet、UniXNU、metal2vulkan、Mesa Turnip 等组件，详见 [`CREDITS.md`](CREDITS.md)。
- 本仓新增脚本与文档：MIT（见 [`LICENSE`](LICENSE)）。