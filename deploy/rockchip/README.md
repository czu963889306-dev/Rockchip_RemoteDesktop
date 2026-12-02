# RockchipRemoteDesktop 瑞芯微板卡部署与验证

RockchipRemoteDesktop 面向瑞芯微 RK 系列 Linux 板卡。以下部署配置和测试数据来自已支持并完成实机验证的 **RK3576**，系统为 Ubuntu 22.04（ARM64），桌面为 GNOME Wayland。在其他 RK 板卡上部署时，先用 `kms-source` 确认活动显示输出，再验证目标镜像中的 RGA 缩放与 MPP 编码。[显示设备探测](#显示设备探测)

| 仓库位置 | 实机用途 |
| --- | --- |
| `codec/scanout.py` | 位于 `/opt/qtremotedesktop-codec/`，读取 KMS 显示输出，用 RGA 缩放和 MPP 编码 H.264 |
| `systemd/system/` | 系统级采集 socket 和按连接启动的采集服务 |
| `systemd/user/qtremotedesktop.service` | 桌面用户的服务，在 GNOME 会话内启动 `/opt/qtremotedesktop-host/RockchipRemoteDesktop` |
| `gnome/web-pointer@qtremotedesktop.local/` | GNOME Shell 扩展，网页控制鼠标时隐藏 HDMI 画面里的重复指针 |
| `gnome/start-session` | 这块板的 GNOME 启动脚本，使用镜像提供的 Mali 库 |

从 `rk3576-v1.5.6-r1` 升级时，在桌面用户的终端进入新发布包的解压目录，安装主程序并更新用户服务的启动路径。

```sh
sudo install -m 0755 RockchipRemoteDesktop /opt/qtremotedesktop-host/RockchipRemoteDesktop
install -Dm644 deploy/rockchip/systemd/user/qtremotedesktop.service ~/.config/systemd/user/qtremotedesktop.service
systemctl --user daemon-reload
systemctl --user restart qtremotedesktop.service
```

采集端使用 FFmpeg `8.1.3-Jellyfin` 及与驱动匹配的用户态库。脚本从同一目录加载 `ffmpeg` 和 `lib/`，需要 `kmsgrab`、`scale_rkrga` 和 `h264_rkmpp`。基线实测使用 `/dev/dri/card0`，从 3840×2160 的桌面采集，网页高画质配置输出 1920×1080、48 FPS。

部署时应为目标主机生成自己的 TLS 证书和密钥，并配置网页登录账号及局域网访问范围。当前服务从 `/etc/qtremotedesktop/tls.crt` 和 `/etc/qtremotedesktop/tls.key` 加载证书与密钥。

在瑞芯微 GNOME Wayland 会话中，打开网页的「画质 → 远端桌面缩放」，可以调整共享桌面的文字、图标和窗口大小。按钮列出当前活动显示模式支持的比例。此功能使用桌面用户的会话总线和系统 Python 的 `python3-gi`，适用于单个逻辑显示器。比例在当前 GNOME 会话中生效，重新连接网页也会读回实际值。[GNOME 显示配置接口](https://github.com/GNOME/mutter/blob/42.9/data/dbus-interfaces/org.gnome.Mutter.DisplayConfig.xml)

这块 RK3576 上的 GNOME「设置」会在初始化相机组件时加载 Clutter。它通过 `LD_LIBRARY_PATH` 继承桌面的 Mali 库路径，从左侧 Dock 打开时还会通过 `LD_PRELOAD` 强制加载同一套驱动，导致程序在 `eglGetDisplay` 中崩溃。以下命令安装的启动器会从「设置」进程的这两个变量中移除板卡私有图形库，让「设置」使用系统图形库。请在仓库根目录执行。

```sh
sudo install -Dm755 deploy/rockchip/gnome/gnome-control-center /usr/local/bin/gnome-control-center
sudo install -Dm644 deploy/rockchip/gnome/org.gnome.ControlCenter.service /usr/local/share/dbus-1/services/org.gnome.ControlCenter.service
```

## 显示设备探测

在目标板安装 C/C++ 编译器、pkg-config、libdrm-dev 和 libjpeg-turbo 开发包后，运行 `make -C deploy/rockchip/codec install` 安装探测程序和采集脚本。外部 FFmpeg 和与目标内核兼容的 MPP/RGA 库放在同一安装目录。服务模板中的用户名和 socket 组应对应目标系统的桌面用户。

每次建立采集连接时，`kms-source` 遍历 DRM 设备和启用的 CRTC，根据活动主平面读出实际卡号、平面 ID、帧缓冲尺寸和像素格式。服务端在 FLV2 请求中发送所选桌面的源尺寸。两者匹配才启用直接采集。无 RGA 设备时，线性且格式可识别的帧缓冲可以使用软件缩放，再交给 MPP 编码。多屏无法唯一定位、驱动不兼容或没有可用主平面时，由原有桌面采集接手。连续失败的硬件重试间隔上限为 60 秒。

运行 `/opt/qtremotedesktop-codec/kms-source` 可查看实际选择。这块 RK3576 已验证显示探测、尺寸不匹配时的拒绝和旧版 FLV1 兼容。其他 RK 芯片需要在相应镜像上验证驱动和帧率。

## 网页局部更新

登录网页并进入 WebRTC 模式后，服务端会为一个查看者建立局部更新流。局部更新和输入共用已经登录的 WebSocket。浏览器收到首张桌面图后，在 Canvas 上绘制来自实际显示缓冲区的像素。网页指针继续由浏览器本地绘制。其他查看者使用原有的 H.264 视频。

这种方式适用于能映射的线性 32 位 RGB 主平面，当前局部更新的输出上限为 230.4 万像素。大范围持续变化时网页恢复播放 WebRTC，画面稳定后重新接收完整桌面图。慢连接、模式切换、断线或不支持的格式都会释放局部更新流。局部更新使用原有的服务端口和桌面会话。

默认编译的 CPU 路径先检查网格，再分段检查网格之间的像素。对提供 DMA-BUF 导入的 Mali 驱动，还可以安装 OpenCL 比较模块。编译需要 Khronos OpenCL C 头文件和 OpenCL 运行库。

```sh
make -C deploy/rockchip/codec install
make -C deploy/rockchip/codec install-opencl
```

运行库可以由系统提供。对随镜像单独发布驱动的板卡，可以将该板驱动匹配的 `libOpenCL.so.1` 和所需运行库放在 `/opt/qtremotedesktop-codec/opencl/`。服务端会检查 GPU 扩展和导入结果，再决定是否启用这个模块。内核、Mali 用户态库和 FFmpeg/RGA/MPP 仍需与板卡镜像相匹配。[Arm DMA-BUF 导入扩展](https://registry.khronos.org/OpenCL/extensions/arm/cl_arm_import_memory.txt)

可选的 `qtremotedesktop-interactive-power.service` 受 `/etc/qtremotedesktop/interactive-performance` 标志文件控制。安装系统服务并创建这个文件后，采集期间会将支持的 CPU、GPU 和 DMC governor 调为 `performance`。系统服务在最后一个采集连接关闭后恢复之前的策略。提高时钟会增加功耗和发热。

## 复测鼠标响应

在共享的 GNOME 图形会话运行 `python3 deploy/rockchip/tests/latency-panel.py`，需要 Python GI、GTK 3 和 Cairo。将出现的测试窗口完整保留在画面中。在查看端使用 Chromium 和可被 Node.js 加载的 `playwright-core` 运行下面的测试。

```sh
CHROMIUM=/path/to/chromium node deploy/rockchip/tests/latency.cjs https://board:8443 webuser /path/to/password-file
```

脚本通过正常登录页面连接桌面，使用真实浏览器鼠标事件触发 GTK 窗口变色，在网页绘制对应像素时记录延迟。默认采样 100 次，并报告匹配数、超时数、低于 50 毫秒的次数和 P50/P95/最大值。设置 `DRAG=1` 可测按住鼠标移动，`SAMPLES` 可调整次数。`SWEEP=1` 连续拖动 5 秒，同时报告输入次数和浏览器实际画面更新次数。使用测试用自签名证书时，可显式设置 `TEST_SELF_SIGNED=1`。设置 `DIRECT=1` 会在本次测试进程的 `NO_PROXY` 中加入目标主机，可用于对照现有代理路径。当前标定窗口按 1080p 查看尺寸设计。物理鼠标采样、客户端面板扫描和像素响应时间需要用外部设备检测。

全屏运动测试使用 GPU 绘制的移动条纹和一个六位帧号。在板卡的图形会话编译并运行测试窗口，再在查看端运行同一个浏览器脚本并设置 `MOTION=1`。脚本从实际显示的视频帧还原帧号，输出 5 秒内的不同画面数以及根据帧号推算的源刷新率。窗口 25 秒后自动关闭。

```sh
c++ -O2 -fPIC deploy/rockchip/tests/motion.cpp -o /tmp/rd-motion $(pkg-config --cflags --libs Qt5Gui)
QT_QPA_PLATFORM=wayland /tmp/rd-motion
```

复测画布切换时，保留一个网页查看者，让桌面中心显示明亮的静止画面，然后用上面的浏览器命令加上 `RECOVERY=1`。这个测试无需 GTK 测试窗口。它模拟局部更新画布失效和恢复，检查底层视频继续解码，并从浏览器实际截图对比切换前后的可见像素。

## RK3576 实测

2026-12-01 的板卡使用 GNOME Wayland、3840×2160 HDMI 输出，网页为 1920×1080，H.264 配置为 60 FPS。以下各行都在同板 Chromium 中通过局域网地址登录，分别执行 100 次真实鼠标动作，所有动作都观察到了对应的 GTK 像素变化。延迟从浏览器收到鼠标事件计到网页绘制后的采样。P95 使用最近秩法。

| 查看路径 | 动作 | P50 | P95 | 最大值 | 低于 50 ms |
| --- | --- | ---: | ---: | ---: | ---: |
| 局域网地址，本机直连 | 移动 | 36.6 ms | 50.6 ms | 69.1 ms | 93/100 |
| 局域网地址，本机直连 | 按住拖动 | 35.8 ms | 49.8 ms | 60.2 ms | 95/100 |
| 板上原有 HTTP 代理 | 移动 | 55.5 ms | 76.5 ms | 92.3 ms | 32/100 |
| 板上原有 HTTP 代理 | 按住拖动 | 55.8 ms | 69.1 ms | 150.2 ms | 31/100 |

同一代理路径的原始 30 FPS 版本，鼠标移动中位数为 116.5 ms。本机直连与经另一台局域网主机转发的路径，通过服务端实际套接字对端地址进行了核对。另一台电脑作为真实查看端时，网络和浏览器需要单独测量。

全屏图案测试在硬件编码输出中实测到 59.6 个编码帧/秒，逐帧读取画面内的序号后为 52.1 个不同画面/秒。在板上同时运行无硬件解码的 Chromium 时，两轮全屏实测为 30.1 和 29.2 个不同画面/秒。快速连续拖动压力测试的一个采样窗口内，HDMI 缓冲区为 32.4 次变化/秒，网页为 18.6 次/秒。这组结果仍未达到所有交互都低于 50 ms、网页持续至少 30 个不同画面/秒的目标。
