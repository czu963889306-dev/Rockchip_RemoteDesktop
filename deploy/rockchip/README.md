# RK3576 实机基线

这份源码对应 Ubuntu 22.04、ARM64、GNOME Wayland 上运行的网页远程桌面。上游版本为 [QtRemoteDesktop 1.5.6](https://github.com/spygg/QtRemoteDesktop/tree/4530c0b3ae620573bdc70c66a9431a64ea94c3fa)。网页鼠标、帧边界解析和 WebRTC 时间戳的修改在 `src/remotedesk` 下。

| 仓库位置 | 实机用途 |
| --- | --- |
| `codec/scanout.py` | 位于 `/opt/qtremotedesktop-codec/`，读取 KMS 显示输出，用 RGA 缩放和 MPP 编码 H.264 |
| `systemd/system/` | 系统级采集 socket 和按连接启动的采集服务 |
| `systemd/user/qtremotedesktop.service` | 桌面用户的服务，在 GNOME 会话内启动 `/opt/qtremotedesktop-host/QtRemoteDesktop` |
| `gnome/web-pointer@qtremotedesktop.local/` | GNOME Shell 扩展，网页控制鼠标时隐藏 HDMI 画面里的重复指针 |
| `gnome/start-session` | 这块板的 GNOME 启动脚本，使用镜像提供的 Mali 库 |

采集端使用 FFmpeg `8.1.3-Jellyfin` 及与驱动匹配的用户态库。脚本从同一目录加载 `ffmpeg` 和 `lib/`，需要 `kmsgrab`、`scale_rkrga` 和 `h264_rkmpp`。基线实测使用 `/dev/dri/card0`，从 3840×2160 的桌面采集，网页高画质配置输出 1920×1080、48 FPS。

部署时应为目标主机生成自己的 TLS 证书和密钥，并配置网页登录账号及局域网访问范围。当前服务从 `/etc/qtremotedesktop/tls.crt` 和 `/etc/qtremotedesktop/tls.key` 加载证书与密钥。

## 显示设备探测

在目标板安装 C 编译器、pkg-config 和 libdrm 开发包后，运行 `make -C deploy/rockchip/codec install` 安装探测程序和采集脚本。外部 FFmpeg 和与目标内核兼容的 MPP/RGA 库放在同一安装目录。服务模板中的用户名和 socket 组应对应目标系统的桌面用户。

每次建立采集连接时，`kms-source` 遍历 DRM 设备和启用的 CRTC，根据活动主平面读出实际卡号、平面 ID、帧缓冲尺寸和像素格式。服务端在 FLV2 请求中发送所选桌面的源尺寸。两者匹配才启用直接采集。无 RGA 设备时，线性且格式可识别的帧缓冲可以使用软件缩放，再交给 MPP 编码。多屏无法唯一定位、驱动不兼容或没有可用主平面时，由原有桌面采集接手。连续失败的硬件重试间隔上限为 60 秒。

运行 `/opt/qtremotedesktop-codec/kms-source` 可查看实际选择。这块 RK3576 已验证显示探测、尺寸不匹配时的拒绝和旧版 FLV1 兼容。其他 RK 芯片需要在相应镜像上验证驱动和帧率。
