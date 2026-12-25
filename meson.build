project('ok-de-html', 'c',
        version: '0.2.0',
        license: 'GPL-3.0-or-later',
        default_options: ['c_std=gnu11', 'warning_level=2'])

cc = meson.get_compiler('c')
x11_dep = cc.find_library('X11', required: true)
xrandr_dep = cc.find_library('Xrandr', required: true)
pthread_dep = dependency('threads')
dl_dep = cc.find_library('dl', required: true)
openssl_dep = dependency('openssl', required: false)
util_dep = cc.find_library('util', required: false)
zlib_dep = cc.find_library('z', required: true)
inc = include_directories('.')

okde_compat = static_library('okde_compat',
  ['common/okde_glib.c', 'common/okde_json.c'],
  dependencies: [pthread_dep],
  install: false)
okde_compat_dep = declare_dependency(link_with: okde_compat)

executable('ok-de-backendd', 'backendd/main.c',
  include_directories: inc,
  dependencies: [okde_compat_dep, pthread_dep, util_dep, x11_dep],
  install: true,
  install_dir: get_option('bindir'))

executable('ok-de-wmhelper', 'wmhelper/main.c',
  include_directories: inc,
  dependencies: [okde_compat_dep, x11_dep, xrandr_dep],
  install: true,
  install_dir: get_option('bindir'))

executable('ok-de-shell', 'shell/main.c',
  include_directories: inc,
  dependencies: [okde_compat_dep, pthread_dep, dl_dep],
  install: true,
  install_dir: get_option('bindir'))

executable('ok-de-wm', 'x11/wm.c',
  include_directories: inc,
  dependencies: [x11_dep],
  install: true,
  install_dir: get_option('bindir'))

executable('ok-de-settingsd', 'x11/settingsd.c',
  include_directories: inc,
  dependencies: [x11_dep],
  install: true,
  install_dir: get_option('bindir'))

executable('ok-de-session', 'x11/session.c',
  include_directories: inc,
  install: true,
  install_dir: get_option('bindir'))

executable('ok-de-screenshot', 'x11/screenshot.c',
  include_directories: inc,
  dependencies: [x11_dep, zlib_dep],
  install: true,
  install_dir: get_option('bindir'))

install_data(
  'scripts/ok-de-shell-session',
  'scripts/ok-de-start',
  'scripts/ok-de-autostart',
  install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')

install_data('data/system/rc.4.local',
  install_dir: get_option('datadir') / 'ok-de' / 'system',
  install_mode: 'rwxr-xr-x')

install_subdir('ui', install_dir: get_option('datadir') / 'ok-de')

# ------------------------------------------------------------------
# Independent ok-de applications (C host + HTML/CSS/JS UI)
# ------------------------------------------------------------------
okde_apps = [
  'ok-de-settings', 'ok-de-editor', 'ok-de-browser', 'ok-de-calculator',
  'ok-de-calendar', 'ok-de-video', 'ok-de-music', 'ok-de-mail', 'ok-de-paint',
  'ok-de-burn', 'ok-de-screenrecord', 'ok-de-livecast', 'ok-de-wechat', 'ok-de-games-doudizhu', 'ok-de-games-shark', 'ok-de-games-house', 'ok-de-games-go', 'ok-de-games-xiangqi', 'ok-de-games-gomoku', 'ok-de-games-dj', 'ok-de-games-plane',
  'ok-de-power', 'ok-de-network', 'ok-de-printer',
]

okde_common_ui = files(
  'ui/common/okde.css',
  'ui/common/okde.js',
  'ui/common/apps.css',
  'ui/common/media.js',
)

foreach app : okde_apps
  app_sources = ['apps/app_host.c', 'apps/' + app + '.c']
  app_deps = [okde_compat_dep, pthread_dep, dl_dep]
  app_c_args = []
  if app == 'ok-de-mail'
    app_sources += ['apps/mail_net.c']
    if openssl_dep.found()
      app_deps += [openssl_dep]
      app_c_args += ['-DHAVE_OPENSSL']
    endif
  endif
  executable(app, app_sources,
    include_directories: inc,
    dependencies: app_deps,
    c_args: app_c_args,
    install: true,
    install_dir: get_option('bindir'))
  install_subdir('ui/apps/' + app,
    install_dir: get_option('datadir') / 'ok-de' / 'apps')
  install_data(okde_common_ui,
    install_dir: get_option('datadir') / 'ok-de' / 'apps' / app / 'common')
endforeach

okde_desktop_files = files(
  'data/applications/ok-de-settings.desktop',
  'data/applications/ok-de-editor.desktop',
  'data/applications/ok-de-browser.desktop',
  'data/applications/ok-de-calculator.desktop',
  'data/applications/ok-de-calendar.desktop',
  'data/applications/ok-de-video.desktop',
  'data/applications/ok-de-music.desktop',
  'data/applications/ok-de-mail.desktop',
  'data/applications/ok-de-paint.desktop',
  'data/applications/ok-de-games-doudizhu.desktop',
  'data/applications/ok-de-games-shark.desktop',
  'data/applications/ok-de-games-house.desktop',
  'data/applications/ok-de-games-go.desktop',
  'data/applications/ok-de-games-xiangqi.desktop',
  'data/applications/ok-de-games-gomoku.desktop',
  'data/applications/ok-de-games-dj.desktop',
  'data/applications/ok-de-games-plane.desktop',
  'data/applications/ok-de-screenshot.desktop',
  'data/applications/ok-de-burn.desktop',
  'data/applications/ok-de-screenrecord.desktop',
  'data/applications/ok-de-livecast.desktop',
  'data/applications/ok-de-wechat.desktop',
  'data/applications/ok-de-power.desktop',
  'data/applications/ok-de-network.desktop',
  'data/applications/ok-de-printer.desktop',
)
install_data(okde_desktop_files,
  install_dir: get_option('datadir') / 'applications')
