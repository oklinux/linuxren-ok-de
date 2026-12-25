# linuxren-ok-de

ok-de 桌面环境：公共宿主和后端使用 C，桌面界面使用 HTML/CSS/JS，Web 引擎在安装时绑定一个，运行期不自动探测、不切换、不回退，不使用 HTTP/SSE/WebSocket 端口。

除 Web 引擎插件适配器必须使用对应工具包外，原生组件尽量只依赖 X11 相关库和 libc。

## 组件

| 组件 | 语言 | 说明 |
|---|---|---|
| `ok-de-wm` | C | 纯 Xlib 窗口管理器；EWMH 根属性、标题栏框架、移动/缩放/边缘吸附平铺/最大化/全屏/阴影/最小化/恢复/工作区/Alt+Tab 切换/键盘快捷键/焦点/关闭，支持停靠栏 strut 工作区 |
| `ok-de-settingsd` | C | 纯 Xlib XSETTINGS 守护进程，设置 XSETTINGS 与 Xft 资源属性 |
| `ok-de-wmhelper` | C | Xlib + EWMH + Xrandr 窗口/工作区/显示器辅助服务 |
| `ok-de-backendd` | C | Unix socket JSON-RPC 后端；设置、应用、文件、PTY、会话接口 |
| `ok-de-shell` | C | 动态加载安装时绑定的 Web 引擎，管理 surface 生命周期、窗口几何，并桥接前端 `window.okde` 与后端 socket |
| `ok-de-session` | C | 最小会话启动封装，直接执行同安装目录下的 `ok-de-shell-session` |
| `ok-de-shell-session` | sh | 按顺序启动窗口管理器、XSettings 守护、窗口辅助服务、后端和壳层 |
| QtWebEngine 适配器（Qt6 / Qt5） | C++（C ABI 导出） | QtWebEngine 6 / 5 引擎插件 |
| QtWebKit 适配器 | C++（Qt5 WebKitWidgets） | QtWebKit 引擎插件 |
| WebKitGTK 适配器 | C（GTK3 + webkit2gtk-4.x） | WebKitGTK 引擎插件 |
| UI 静态资源 | HTML/CSS/JS | 面板、桌面、启动器、设置、文件、终端；支持窗口标题栏拖动、右下角缩放、最大化/还原，任务栏/主题/壁纸设置即时生效；兼容 QtWebKit 旧 JS 引擎；配色/布局参照红旗 Linux 桌面 4.1 经典蓝 |

公共代码内部提供轻量 JSON 与 GLib/GIO 兼容层，不链接 `json-c`、`glib`、`gio` 或 GTK 控件库。各 Web 引擎插件保留各自工具包依赖：

- WebKitGTK 插件：GTK3、WebKit2GTK
- QtWebKit 插件：Qt5、Qt5 WebKitWidgets
- QtWebEngine 插件：Qt5 或 Qt6 WebEngine

## 架构要点

- 引擎绑定配置：`/etc/ok-de/webengine.conf`，示例值 `webkitgtk`、`qtwebkit`、`qtwebengine5`、`qtwebengine6`。
- 引擎插件目录：相对安装前缀的 `lib/ok-de/shell/engines/`，文件名为 `libok-de-engine-<name>.so`。
- UI 目录：相对安装前缀的 `share/ok-de/ui/`；页面通过 `okde-ui://<page>/index.html` 加载，适配器映射到该目录并阻止目录外导航。
- 本地服务：`$XDG_RUNTIME_DIR/ok-de/backend.sock`（目录 0700、socket 0600、SO_PEERCRED 校验 UID）；帧格式为 4 字节大端长度 + JSON。
- 原生桥：前端统一使用 `window.okde.call(method, params)` / `window.okde.on(event, cb)`；QtWebEngine 走 QWebChannel，QtWebKit 走注入 QObject，WebKitGTK 走 `webkit.messageHandlers`。
- 桌面空白处和桌面图标支持右键菜单：打开终端、文件管理器、启动器、桌面设置，以及切换显示桌面图标；图标右键首项可直接打开对应应用。
- 窗口关闭采用隐藏缓存（不销毁 WebEngine 页面），避免运行期销毁页面导致引擎 profile 释放顺序问题；会话退出时统一清理。
- 窗口几何由 shell 维护，前端通过 `shell.moveSurface` / `shell.resizeSurface` / `shell.toggleMaximize` / `shell.getSurface` 这些本地 RPC 操作；关闭再打开保留上次位置和大小。
- `settings.set` 成功后广播 `settings.changed`：shell 即时调整任务栏高度/位置及桌面 surface 几何，桌面页同步更新图标起点、图标尺寸、显示状态、壁纸与主题提示，公共脚本同步切换 `data-theme`；设置写入前由 backend 按类型/范围校验，非法值返回 `INVALID_PARAMS`。
- 壁纸 `wallpaper` 是已有图片的绝对路径（留空恢复内置经典蓝渐变壁纸），由桌面页以 `file://` URL 渲染，不经过 HTTP。主题 `theme` 支持 `redflag-classic`（红旗 4.1 经典蓝）与 `classic-blue`（经典蓝·简）。
- 会话入口 `ok-de-start`（或直接运行 `ok-de-session`）最终通过 `ok-de-shell-session` 启动完整会话；`ok-de-session` 不依赖 Xfce/GTK/GLib。
- 系统自启：`ok-de-autostart enable` 将 Slackware `/etc/inittab` 切到 runlevel 4 并安装 `/etc/rc.d/rc.4.local`（启动 `/usr/lib/ok-de/bin/ok-de-start`）；`ok-de-autostart disable` 恢复文本登录 runlevel 3；`status` 查看状态。Slackware 安装包 `packaging/slackware/doinst.sh` 默认执行 enable；`QtWebEngineProcess` 路径由 ok-de 会话脚本和 QtWebEngine 插件根据 Qt 安装路径、实际加载的 WebEngine 库目录及 lib/lib64 布局自动探测，不写死单一目录。

## 目录

```
common/                   本地 JSON、GLib/GIO 兼容层、RPC 与引擎 C ABI 头
backendd/                 公共 C 后端
wmhelper/                 EWMH/X11 窗口辅助服务
shell/                    公共 C 宿主
x11/                      纯 Xlib 窗口管理器、XSETTINGS 守护、会话启动封装
engines/qtwebengine/      QtWebEngine 5/6 适配器 + CMake
engines/qtwebkit/         QtWebKit 适配器 + CMake
engines/webkitgtk/        WebKitGTK 适配器 + CMake
ui/                       面板、桌面、启动器、设置、文件、终端
config/webengine.conf     引擎绑定配置示例
scripts/ok-de-shell-session  会话启动脚本
scripts/ok-de-start      启动 X/ok-de（交互或 rc.4.local 自启）
scripts/ok-de-autostart  enable|disable|status 管理 runlevel 4 自启
data/system/rc.4.local   Slackware rc.4.local 启动钩子
packaging/slackware/doinst.sh  Slackware 安装后脚本
meson.build               C 公共组件构建配置
```

## 构建

依赖：C 编译器、Meson、Ninja、libX11 开发包、libXrandr 开发包；引擎适配器另需对应工具包。

```sh
meson setup build-c --prefix=/usr/lib/ok-de
ninja -C build-c
```

安装 C 组件、UI 与会话脚本：

```sh
ninja -C build-c install
```

QtWebEngine 适配器（按可用 Qt 版本分别构建）：

```sh
cmake -S engines/qtwebengine -B build-qt6 -DQT_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
cmake --build build-qt6 -j
cmake -S engines/qtwebengine -B build-qt5 -DQT_MAJOR=5 -DCMAKE_BUILD_TYPE=Release
cmake --build build-qt5 -j
```

产物：`build-qt6/libok-de-engine-qtwebengine6.so`、`build-qt5/libok-de-engine-qtwebengine5.so`。

QtWebKit 与 WebKitGTK 适配器：

```sh
cmake -S engines/qtwebkit -B build-qtwebkit -DCMAKE_BUILD_TYPE=Release
cmake --build build-qtwebkit -j
cmake -S engines/webkitgtk -B build-webkitgtk -DCMAKE_BUILD_TYPE=Release
cmake --build build-webkitgtk -j
```

产物：`build-qtwebkit/libok-de-engine-qtwebkit.so`、`build-webkitgtk/libok-de-engine-webkitgtk.so`。把选定引擎的 `.so` 安装到 `<prefix>/lib/ok-de/shell/engines/`，并只在配置中填写对应引擎名。

## 配置

`config/webengine.conf` 示例：

```ini
engine = webkitgtk
```

安装时选定 `webkitgtk`、`qtwebkit`、`qtwebengine5` 或 `qtwebengine6` 之一，并放到 `/etc/ok-de/webengine.conf`（或前缀内的 `etc/ok-de/webengine.conf`）。运行期只加载该引擎，不探测、不切换、不回退。

## 临时前缀运行

不安装到系统目录时，可使用临时 prefix 和临时运行目录：

```sh
export OKDE_PREFIX=/tmp/okde-prefix
meson setup build-c --prefix="$OKDE_PREFIX"
ninja -C build-c install
# 将选定的引擎 .so 放到 $OKDE_PREFIX/lib/ok-de/shell/engines/
printf 'engine = webkitgtk\n' > "$OKDE_PREFIX/etc/ok-de/webengine.conf"  # 示例
export XDG_RUNTIME_DIR=/tmp/okde-runtime
export XDG_CONFIG_HOME=/tmp/okde-config
export XDG_DATA_HOME=/tmp/okde-data
export HOME=/tmp/okde-home
mkdir -p "$XDG_RUNTIME_DIR/ok-de" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$HOME"
chmod 700 "$XDG_RUNTIME_DIR/ok-de"
"$OKDE_PREFIX/bin/ok-de-shell-session"
```

在 Xvfb 或无头环境以 root 运行 QtWebEngine 时，需要关闭 Chromium sandbox：`QTWEBENGINE_DISABLE_SANDBOX=1`、`QTWEBENGINE_CHROMIUM_FLAGS="--no-sandbox --disable-gpu --disable-dev-shm-usage"`。普通桌面用户运行则不需要。

## 安装布局

默认 prefix 约定为 `/usr/lib/ok-de`：

- 可执行文件：`<prefix>/bin/{ok-de-backendd,ok-de-wmhelper,ok-de-shell,ok-de-wm,ok-de-settingsd,ok-de-session,ok-de-shell-session}`
- 引擎插件：`<prefix>/lib/ok-de/shell/engines/libok-de-engine-*.so`
- UI：`<prefix>/share/ok-de/ui/`
- 引擎绑定配置：`/etc/ok-de/webengine.conf`

## 已知边界

- `session.logout/reboot/shutdown` 当前返回 `UNSUPPORTED`，避免在开发/测试环境误操作主机；后续接入登录会话/权限确认流程再启用。
- 已退出终端的 PTY 结构保留为关闭态墓碑，避免事件线程与查找路径出现悬空引用。
- QtWebEngine 5/6、QtWebKit 与 WebKitGTK 的引擎插件互不依赖，安装时只安装并绑定一个 `.so` 即满足运行要求。
- WebKitGTK 适配器在 WebKit2GTK 2.38 上验证；更低版本（如 2.28）未验证，旧版本可能需要调整 `WebKitNavigationAction` 等 API。
- QtWebKit 5.212 没有 PointerEvent、NodeList.forEach、TextEncoder/TextDecoder 和标准 KeyboardEvent.key，前端公共脚本内置了兼容 shim，并在缺失时回退到鼠标事件、UTF-8 手工编解码和 keyCode 键值映射。