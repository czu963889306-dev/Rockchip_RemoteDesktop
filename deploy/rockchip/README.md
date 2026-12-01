# RK3576 实机基线

这份源码对应 Ubuntu 22.04、ARM64、GNOME Wayland 上运行的网页远程桌面。上游版本为 [QtRemoteDesktop 1.5.6](https://github.com/spygg/QtRemoteDesktop/tree/4530c0b3ae620573bdc70c66a9431a64ea94c3fa)。网页鼠标、帧边界解析和 WebRTC 时间戳的修改在 `src/remotedesk` 下。

| 仓库位置 | 实机用途 |
| --- | --- |
| `codec/scanout.py` | 位于 `/opt/qtremotedesktop-codec/`，读取 KMS 显示输出，用 RGA 缩放和 MPP 编码 H.264 |
| `systemd/system/` | 系统级采集 socket 和按连接启动的采集服务 |
| `systemd/user/qtremotedesktop.service` | 桌面用户的服务，在 GNOME 会话内启动 `/opt/qtremotedesktop-host/QtRemoteDesktop` |
| `gnome/web-pointer@qtremotedesktop.local/` | GNOME Shell 扩展，网页控制鼠标时隐藏 HDMI 画面里的重复指针 |
| `gnome/start-session` | 这块板的 GNOME 启动脚本，使用镜像提供的 Mali 库 |

采集端使用 FFmpeg `8.1.3-Jellyfin` 及与驱动匹配的用户态库。脚本从同一目录加载 `ffmpeg` 和 `lib/`，需要 `kmsgrab`、`scale_rkrga` 和 `h264_rkmpp`。该板使用 `/dev/dri/card0`，从 3840×2160 的桌面采集，网页高画质配置输出 1920×1080、48 FPS。

部署时应为目标主机生成自己的 TLS 证书和密钥，并配置网页登录账号及局域网访问范围。当前服务从 `/etc/qtremotedesktop/tls.crt` 和 `/etc/qtremotedesktop/tls.key` 加载证书与密钥。
