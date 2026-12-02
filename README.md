# RockchipRemoteDesktop

> **请在 AI 的帮助下进行部署。如果你是超级大佬，请无视这条提醒。**

**[下载 RK3576 发布包（1.5.6-r2，ARM64）](https://github.com/czu963889306-dev/Rockchip_RemoteDesktop/releases/tag/rk3576-v1.5.6-r2)**

RockchipRemoteDesktop 是专为瑞芯微 RK 系列 Linux 板卡设计的通用网页远程桌面。用浏览器就能操作板卡 HDMI 显示器上的 GNOME 桌面。网页和显示器共享同一个登录会话，在网页里打开的窗口、输入的文字也会出现在板卡屏幕上。网页鼠标由浏览器本地绘制，移动时立即跟手。点击、拖动产生的画面变化则从板卡回传。

**当前支持并已通过实机验证的芯片是 RK3576。** 测试环境为 Ubuntu 22.04（ARM64）和 GNOME Wayland，已验证 HDMI 桌面采集、RGA 缩放、MPP 硬件编码和网页鼠标操作。其他 RK 型号可使用同一套显示设备探测逻辑，仍需在对应板卡和驱动上验证。[其他瑞芯微板卡](#其他瑞芯微板卡)

![通过网页查看 RK3576 的 GNOME 桌面，终端中的 htop 正在显示系统负载](docs/images/rk3576-web-desktop.png)

## 打开网页桌面

在已部署的 RK3576 上登录 GNOME，然后在查看端浏览器打开 `https://板卡地址:8443/`，把“板卡地址”换成板卡的局域网地址。

全新安装后首次登录网页，**默认用户名为 `admin`，默认密码为 `admin`**。已有部署请使用已配置的网页账号和密码。登录后选择 WebRTC 模式。

这套部署使用 8443 提供网页，8444 提供加密的 WebSocket 连接。要复现直连结果，将板卡地址加入浏览器的代理例外。

## 实测帧率与延迟

2026 年 12 月 1 日在 RK3576 上实测时，H.264 编码目标为每秒 60 帧。查看端是**同一块板上的 Chromium，使用软件解码**。每组执行 100 次鼠标动作，从浏览器收到输入事件计时，直到网页上采样到 GTK 测试窗口对应的颜色变化。此口径不含物理鼠标和显示面板的耗时。

| 查看路径 | 鼠标动作 | 中位延迟 | 第 95 百分位延迟 | 低于 50 毫秒 |
| --- | --- | ---: | ---: | ---: |
| 局域网地址直连 | 移动 | 36.6 毫秒 | 50.6 毫秒 | 93/100 次 |
| 局域网地址直连 | 按住拖动 | 35.8 毫秒 | 49.8 毫秒 | 95/100 次 |
| 经原有代理 | 移动 | 55.5 毫秒 | 76.5 毫秒 | 32/100 次 |
| 经原有代理 | 按住拖动 | 55.8 毫秒 | 69.1 毫秒 | 31/100 次 |

全屏运动时，硬件编码器每秒输出 59.6 帧。读取画面里的帧号后，编码流中每秒有 **52.1 个不同画面**。同板浏览器的两轮全屏测试分别显示每秒 **30.1 和 29.2 个不同画面**。快速连续拖动时，HDMI 缓冲区每秒变化 32.4 次，网页每秒显示 18.6 次变化。持续拖动仍低于每秒 30 次更新的目标，直连移动也有 7 次达到或超过 50 毫秒。[完整测试记录与复测命令](deploy/rockchip/README.md#复测鼠标响应)

## 板卡如何把画面送到浏览器

- **采集桌面**　每次连接时枚举 DRM 设备，查找活动显示输出和主平面，核对源分辨率后直接读取显示缓冲区。硬件采集接管后，GNOME 停止重复抓屏。
- **传送视频**　用 RGA 把桌面缩放到网页分辨率，再用 MPP 编码 H.264。采集端逐帧输出，浏览器通过 WebRTC 播放。大范围持续运动走这条视频通道。
- **更新局部画面**　窗口悬停、按钮变色等小范围变化，可以把改变的像素通过已登录的 WebSocket 发给网页。此功能需要可映射的线性 32 位 RGB 主平面，支持的 Mali 驱动可用 OpenCL 比较变化区域。当前一个查看者可接收局部更新，其他查看者继续接收视频。
- **显示鼠标**　浏览器立即显示本地指针。板上的 GNOME 扩展在远程移动时隐藏 HDMI 上的重复指针，使用板卡本地鼠标时恢复显示。[鼠标扩展源码](deploy/rockchip/gnome/web-pointer@qtremotedesktop.local)

## 在板卡上部署

使用 RK3576 和 Ubuntu 22.04（ARM64）时，可下载包含主程序和采集工具的发布包。下列步骤供从源码构建时使用。[下载 RK3576 发布包](https://github.com/czu963889306-dev/Rockchip_RemoteDesktop/releases/tag/rk3576-v1.5.6-r2)

1. **构建桌面服务。** 在仓库根目录执行以下命令。第一行列出当前系统的编译依赖，补齐后执行第二行。用户服务模板从 `/opt/qtremotedesktop-host/RockchipRemoteDesktop` 启动程序，将编译产物 `bin/RockchipRemoteDesktop` 安装到该位置。[编译脚本](src/linux_build_script/build_linux.sh)

   ```sh
   bash src/linux_build_script/build_linux.sh --check-deps
   bash src/linux_build_script/build_linux.sh -j 3
   ```

2. **安装采集工具。** 准备 C/C++ 编译器、`pkg-config`、`libdrm-dev` 和 libjpeg-turbo 开发包，从仓库根目录执行下面的命令。另将与板卡驱动匹配的 FFmpeg 放到 `/opt/qtremotedesktop-codec/ffmpeg`，配套动态库放到同目录的 `lib/`。实测版本为 `8.1.3-Jellyfin`，硬件路径使用 `kmsgrab`、`scale_rkrga` 和 `h264_rkmpp`。[采集工具与可选的 Mali 加速](deploy/rockchip/README.md#显示设备探测)

   ```sh
   make -C deploy/rockchip/codec
   sudo make -C deploy/rockchip/codec install
   sudo /opt/qtremotedesktop-codec/kms-source
   ```

3. **连接桌面会话。** 按模板安装系统采集套接字和对应的采集服务，将桌面用户服务装入 GNOME 会话，并启用网页鼠标扩展。模板使用桌面用户和组 `desktop`。为本板配置 TLS 证书、网页端口与登录账号后，在已登录的桌面用户终端中启动服务。[服务模板](deploy/rockchip/systemd) · [GNOME 会话与扩展](deploy/rockchip/gnome)

   ```sh
   sudo systemctl daemon-reload
   sudo systemctl enable --now qtremotedesktop-capture.socket
   systemctl --user daemon-reload
   systemctl --user enable --now qtremotedesktop.service
   ```

## 其他瑞芯微板卡

移植到其他 RK 型号时，先在已登录的图形桌面上运行 `kms-source`，核对它报告的设备、主平面和尺寸，再验证 RGA 缩放与 MPP 编码。程序运行时选择活动平面，无需写死 `/dev/dri/card0`。缺少 RGA 时，支持的线性缓冲区可用软件缩放。无法唯一定位显示平面或尺寸不符时，服务会回到桌面会话采集。其他型号的驱动组合、实际帧率和延迟仍需在对应板卡上复测。[显示探测实现](deploy/rockchip/codec/kms-source.c) · [网页实测工具](deploy/rockchip/tests)
