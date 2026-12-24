/*
 * ok-de QtWebKit engine adapter (C++ ABI boundary, Qt5 WebKitWidgets).
 * Compiled and runtime-tested against Qt 5.12.8 / QtWebKit 5.212.
 * QtWebKit 5.212 lacks PointerEvent and NodeList.forEach; the shared UI
 * provides shims and a mouse-event fallback for those environments.
 *
 * QtWebKit exposes injected QObjects synchronously to JS, so the bridge is
 * simpler than QtWebEngine: window.okdeBridge.call(method, paramsJson) returns
 * the JSON envelope directly.
 */
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QNetworkRequest>
#include <QString>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>
#include <QWebFrame>
#include <QWebPage>
#include <QWebSettings>
#include <QWebView>
#include <QWidget>
#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <unistd.h>

#include "../../common/okde_engine.h"

namespace {

QApplication *g_app = nullptr;
QString g_uiDir;

void runOnMain(const std::function<void()> &fn)
{
    if (!g_app) return;
    if (QThread::currentThread() == g_app->thread()) {
        fn();
        return;
    }
    QMetaObject::invokeMethod(g_app, [fn]() { fn(); }, Qt::BlockingQueuedConnection);
}

QString canonicalUiDir(const QString &dir)
{
    QFileInfo fi(dir);
    QString c = fi.canonicalFilePath();
    return c.isEmpty() ? QDir::cleanPath(dir) : c;
}

bool pathUnderUiDir(const QString &path)
{
    QString canon = QFileInfo(path).canonicalFilePath();
    if (canon.isEmpty()) canon = QDir::cleanPath(path);
    return canon == g_uiDir || canon.startsWith(g_uiDir + QLatin1Char('/'));
}

QString resolveUiUrl(const QString &url)
{
    const QString prefix = QStringLiteral("okde-ui://");
    if (!url.startsWith(prefix)) return url;
    QString rest = url.mid(prefix.size());
    QString suffix;
    int q = rest.indexOf(QLatin1Char('?'));
    int h = rest.indexOf(QLatin1Char('#'));
    int cut = -1;
    if (q >= 0 && h >= 0) cut = q < h ? q : h;
    else if (q >= 0) cut = q;
    else if (h >= 0) cut = h;
    if (cut >= 0) {
        suffix = rest.mid(cut);
        rest = rest.left(cut);
    }
    while (rest.startsWith(QLatin1Char('/'))) rest.remove(0, 1);
    QString path = QDir(g_uiDir).filePath(rest);
    QString canon = QFileInfo(path).canonicalFilePath();
    if (canon.isEmpty() || !pathUnderUiDir(canon)) {
        qWarning("ok-de-engine(qtwebkit): blocked UI path: %s", qPrintable(url));
        path = QDir(g_uiDir).filePath(QStringLiteral("panel/index.html"));
        canon = QFileInfo(path).canonicalFilePath();
    }
    return QUrl::fromLocalFile(canon).toString(QUrl::FullyEncoded) + suffix;
}

class OkdeWebPage : public QWebPage
{
public:
    explicit OkdeWebPage(QObject *parent = nullptr, bool browser = false)
        : QWebPage(parent), m_browser(browser) {}

protected:
    bool acceptNavigationRequest(QWebFrame *frame, const QNetworkRequest &request,
                                 NavigationType type) override
    {
        (void)type;
        QUrl url = request.url();
        if (url.scheme() == QStringLiteral("about") || url.scheme() == QStringLiteral("qrc"))
            return true;
        if (m_browser && frame && frame != mainFrame() &&
            (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https")))
            return true;
        if (url.isLocalFile()) {
            QString local = url.toLocalFile();
            if (pathUnderUiDir(local)) return true;
            qWarning("ok-de-engine(qtwebkit): blocked navigation to %s", qPrintable(url.toString()));
            return false;
        }
        qWarning("ok-de-engine(qtwebkit): blocked navigation scheme %s", qPrintable(url.scheme()));
        return false;
    }

private:
    bool m_browser;
};

class OkdeBridge : public QObject
{
    Q_OBJECT
public:
    explicit OkdeBridge(QObject *parent = nullptr) : QObject(parent) {}

    void configure(uint32_t surfaceId, okde_engine_rpc_fn rpc, void *userdata)
    {
        m_surfaceId = surfaceId;
        m_rpc = rpc;
        m_userdata = userdata;
    }

public slots:
    QString call(const QString &method, const QString &paramsJson)
    {
        if (!m_rpc) {
            return QStringLiteral(
                "{\"ok\":false,\"error\":{\"code\":\"BRIDGE_NOT_BOUND\",\"message\":\"bridge not bound\"}}");
        }
        QByteArray methodUtf8 = method.toUtf8();
        QByteArray paramsUtf8 = paramsJson.toUtf8();
        char *res = m_rpc(m_userdata, m_surfaceId, methodUtf8.constData(), paramsUtf8.constData());
        QString out = res ? QString::fromUtf8(res)
                          : QStringLiteral(
                                "{\"ok\":false,\"error\":{\"code\":\"BRIDGE_ERROR\",\"message\":\"empty bridge response\"}}");
        if (res) free(res);
        return out;
    }

private:
    uint32_t m_surfaceId = 0;
    okde_engine_rpc_fn m_rpc = nullptr;
    void *m_userdata = nullptr;
};

class Surface
{
public:
    uint32_t id = 0;
    QString kind;
    QWidget *window = nullptr;
    QWebView *view = nullptr;
    OkdeBridge *bridge = nullptr;
};

std::map<uint32_t, Surface *> g_surfaces;
uint32_t g_nextId = 0;

const char *kBridgeJs = R"JS(
(function () {
  var listeners = {};
  function parseMaybe(v) {
    if (typeof v !== "string") return v;
    try { return JSON.parse(v); } catch (e) { return v; }
  }
  window.okde = {
    ready: true,
    call: function (method, params) {
      try {
        if (!window.okdeBridge || !window.okdeBridge.call)
          return Promise.reject({ code: "BRIDGE_UNAVAILABLE", message: "okdeBridge missing" });
        var resp = parseMaybe(window.okdeBridge.call(method, JSON.stringify(params || {})));
        if (resp && resp.ok === true) return Promise.resolve(resp.result);
        if (resp && resp.error) return Promise.reject(resp.error);
        return Promise.reject({ code: "BRIDGE_PROTOCOL", message: "invalid bridge response" });
      } catch (e) {
        return Promise.reject({ code: "BRIDGE_EXCEPTION", message: String(e) });
      }
    },
    on: function (event, cb) {
      if (!listeners[event]) listeners[event] = [];
      listeners[event].push(cb);
      return function () {
        var a = listeners[event] || [];
        var i = a.indexOf(cb);
        if (i >= 0) a.splice(i, 1);
      };
    },
    __dispatch: function (ev) {
      if (!ev || !ev.event) return;
      var a = listeners[ev.event] || [];
      a.slice().forEach(function (cb) {
        try { cb(ev.params || {}); } catch (e) { console.error(e); }
      });
    }
  };
  try { window.dispatchEvent(new Event("okde-ready")); } catch (e) {}
})();
)JS";

QString surfaceTitle(const char *kind)
{
    if (strcmp(kind, "launcher") == 0) return QStringLiteral("ok-de Launcher");
    if (strcmp(kind, "settings") == 0) return QStringLiteral("ok-de Settings");
    if (strcmp(kind, "files") == 0) return QStringLiteral("ok-de Files");
    if (strcmp(kind, "terminal") == 0) return QStringLiteral("ok-de Terminal");
    if (strcmp(kind, "panel") == 0) return QStringLiteral("ok-de Panel");
    if (strcmp(kind, "desktop") == 0) return QStringLiteral("ok-de Desktop");
    if (strcmp(kind, "ok-de-settings") == 0) return QStringLiteral("ok-de 设置中心");
    if (strcmp(kind, "ok-de-calculator") == 0) return QStringLiteral("ok-de 计算器");
    if (strcmp(kind, "ok-de-paint") == 0) return QStringLiteral("ok-de 画图");
    if (strcmp(kind, "ok-de-burn") == 0) return QStringLiteral("ok-de 光盘刻录");
    if (strcmp(kind, "ok-de-screenrecord") == 0) return QStringLiteral("ok-de 录屏");
    if (strcmp(kind, "ok-de-livecast") == 0) return QStringLiteral("ok-de 直播助手");
    if (strcmp(kind, "ok-de-wechat") == 0) return QStringLiteral("ok-de 网页版微信");
    if (strcmp(kind, "ok-de-editor") == 0) return QStringLiteral("ok-de 文本编辑器");
    if (strcmp(kind, "ok-de-calendar") == 0) return QStringLiteral("ok-de 日历");
    if (strcmp(kind, "ok-de-browser") == 0) return QStringLiteral("ok-de 浏览器");
    if (strcmp(kind, "ok-de-video") == 0) return QStringLiteral("ok-de 视频播放器");
    if (strcmp(kind, "ok-de-music") == 0) return QStringLiteral("ok-de 音乐播放器");
    if (strcmp(kind, "ok-de-mail") == 0) return QStringLiteral("ok-de 邮件");
    if (strcmp(kind, "ok-de-games-doudizhu") == 0) return QStringLiteral("ok-de 斗地主");
    if (strcmp(kind, "ok-de-games-shark") == 0) return QStringLiteral("ok-de 大鲨鱼");
    if (strcmp(kind, "ok-de-games-house") == 0) return QStringLiteral("ok-de 拆房子");
    if (strcmp(kind, "ok-de-games-go") == 0) return QStringLiteral("ok-de 围棋");
    if (strcmp(kind, "ok-de-games-xiangqi") == 0) return QStringLiteral("ok-de 象棋");
    if (strcmp(kind, "ok-de-games-gomoku") == 0) return QStringLiteral("ok-de 五子棋");
    if (strcmp(kind, "ok-de-games-dj") == 0) return QStringLiteral("ok-de 打碟机");
    if (strcmp(kind, "ok-de-games-plane") == 0) return QStringLiteral("ok-de 打飞机");
    if (kind && *kind) return QString::fromUtf8(kind);
    return QStringLiteral("ok-de");
}

void injectBridge(Surface *s)
{
    if (!s || !s->view || !s->view->page() || !s->view->page()->mainFrame()) return;
    QWebFrame *frame = s->view->page()->mainFrame();
    frame->addToJavaScriptWindowObject(QStringLiteral("okdeBridge"), s->bridge);
    frame->evaluateJavaScript(QString::fromUtf8(kBridgeJs));
}


static void applyX11WindowType(QWidget *w, const char *kind)
{
    if (!w) return;
    WId wid = w->winId();
    if (!wid) return;
    Display *dpy = XOpenDisplay(nullptr);
    if (!dpy) return;
    const char *atomName = "_NET_WM_WINDOW_TYPE_NORMAL";
    if (kind && strcmp(kind, "panel") == 0) atomName = "_NET_WM_WINDOW_TYPE_DOCK";
    else if (kind && strcmp(kind, "desktop") == 0) atomName = "_NET_WM_WINDOW_TYPE_DESKTOP";
    Atom typeAtom = XInternAtom(dpy, atomName, False);
    Atom propAtom = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    XChangeProperty(dpy, (Window)wid, propAtom, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&typeAtom, 1);
    XFlush(dpy);
    XCloseDisplay(dpy);
}

static void applyX11State(QWidget *w, const char *atomName, bool add)
{
    if (!w) return;
    WId wid = w->winId();
    if (!wid) return;
    Display *dpy = XOpenDisplay(nullptr);
    if (!dpy) return;
    Window root = DefaultRootWindow(dpy);
    Atom stateAtom = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom targetAtom = XInternAtom(dpy, atomName, False);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = (Window)wid;
    ev.xclient.message_type = stateAtom;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = add ? 1 : 0;
    ev.xclient.data.l[1] = (long)targetAtom;
    ev.xclient.data.l[2] = 0;
    ev.xclient.data.l[3] = 1;
    ev.xclient.data.l[4] = 0;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
    XCloseDisplay(dpy);
}

uint32_t createSurfaceImpl(const char *kind, const char *url,
                           int x, int y, int width, int height, uint32_t flags)
{
    if (!g_app) return 0;
    if (width < 1) width = 1;
    if (height < 1) height = 1;

    Surface *s = new Surface();
    s->id = ++g_nextId;
    s->kind = QString::fromUtf8(kind ? kind : "unknown");

    QWidget *window = new QWidget();
    window->setWindowTitle(surfaceTitle(kind ? kind : ""));
    Qt::WindowFlags wf = Qt::Window | Qt::FramelessWindowHint;
    window->setWindowFlags(wf);
    window->setGeometry(x, y, width, height);
    if (flags & OKDE_SURFACE_FLAG_TRANSPARENT)
        window->setAttribute(Qt::WA_TranslucentBackground, true);

    QWebView *view = new QWebView(window);
    const bool isBrowser = (s->kind == QStringLiteral("ok-de-browser"));
    OkdeWebPage *page = new OkdeWebPage(view, isBrowser);
    view->setPage(page);

    QWebSettings *gs = QWebSettings::globalSettings();
    gs->setAttribute(QWebSettings::JavascriptEnabled, true);
    gs->setAttribute(QWebSettings::LocalContentCanAccessFileUrls, true);
    gs->setAttribute(QWebSettings::LocalContentCanAccessRemoteUrls, false);
    gs->setAttribute(QWebSettings::JavascriptCanOpenWindows, false);
    gs->setAttribute(QWebSettings::DeveloperExtrasEnabled, true);
    page->settings()->setAttribute(QWebSettings::LocalContentCanAccessFileUrls, true);
    page->settings()->setAttribute(QWebSettings::LocalContentCanAccessRemoteUrls, isBrowser);

    OkdeBridge *bridge = new OkdeBridge(view);
    s->bridge = bridge;
    bridge->configure(s->id, nullptr, nullptr);
    QObject::connect(page->mainFrame(), &QWebFrame::javaScriptWindowObjectCleared, view, [s]() {
        if (!s || !s->view || !s->view->page() || !s->view->page()->mainFrame()) return;
        s->view->page()->mainFrame()->addToJavaScriptWindowObject(QStringLiteral("okdeBridge"), s->bridge);
    });
    /* Evaluate the wrapper on loadFinished: doing it inside
       javaScriptWindowObjectCleared can run before the document's JS context is ready. */
    QObject::connect(view, &QWebView::loadFinished, view, [s](bool ok) {
        if (!ok || !s || !s->view || !s->view->page() || !s->view->page()->mainFrame()) return;
        injectBridge(s);
    });
    view->setContextMenuPolicy(Qt::NoContextMenu);

    QVBoxLayout *layout = new QVBoxLayout(window);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(view);

    s->window = window;
    s->view = view;
    g_surfaces[s->id] = s;
    window->show();
    applyX11WindowType(window, kind);
    if (flags & OKDE_SURFACE_FLAG_ALWAYS_TOP) applyX11State(window, "_NET_WM_STATE_ABOVE", true);
    if (flags & OKDE_SURFACE_FLAG_ALWAYS_BOTTOM) applyX11State(window, "_NET_WM_STATE_BELOW", true);
    if (flags & OKDE_SURFACE_FLAG_SKIP_TASKBAR) applyX11State(window, "_NET_WM_STATE_SKIP_TASKBAR", true);
    view->load(QUrl(resolveUiUrl(QString::fromUtf8(url ? url : ""))));
    return s->id;
}

void destroySurfaceImpl(uint32_t id)
{
    auto it = g_surfaces.find(id);
    if (it == g_surfaces.end()) return;
    Surface *s = it->second;
    g_surfaces.erase(it);
    if (s->window) s->window->deleteLater();
    delete s;
}

Surface *findSurface(uint32_t id)
{
    auto it = g_surfaces.find(id);
    return it == g_surfaces.end() ? nullptr : it->second;
}

int engine_init(const char *ui_dir, const char *config_file)
{
    (void)config_file;
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    static int argc = 1;
    static char arg0[] = "ok-de-shell";
    static char *argv[] = {arg0, nullptr};
    g_app = new QApplication(argc, argv);
    g_app->setApplicationName(QStringLiteral("ok-de"));
    g_uiDir = canonicalUiDir(QString::fromUtf8(ui_dir ? ui_dir : ""));
    if (g_uiDir.isEmpty()) g_uiDir = QDir::currentPath();
    return 0;
}

void engine_shutdown(void)
{
    runOnMain([]() {
        for (auto &kv : g_surfaces) {
            if (kv.second->window) kv.second->window->close();
            delete kv.second;
        }
        g_surfaces.clear();
        if (g_app) {
            g_app->quit();
            delete g_app;
            g_app = nullptr;
        }
    });
}

int engine_run(void)
{
    if (!g_app) return 1;
    return g_app->exec();
}

void engine_quit(void)
{
    runOnMain([]() {
        if (g_app) g_app->quit();
    });
}

uint32_t engine_create_surface(const char *kind, const char *url,
                               int x, int y, int width, int height, uint32_t flags)
{
    uint32_t id = 0;
    runOnMain([&]() {
        id = createSurfaceImpl(kind, url, x, y, width, height, flags);
    });
    return id;
}

void engine_destroy_surface(uint32_t id)
{
    runOnMain([id]() { destroySurfaceImpl(id); });
}

void engine_show_surface(uint32_t id)
{
    runOnMain([id]() {
        Surface *s = findSurface(id);
        if (s && s->window) { s->window->show(); applyX11WindowType(s->window, s->kind.toUtf8().constData()); }
    });
}

void engine_hide_surface(uint32_t id)
{
    runOnMain([id]() {
        Surface *s = findSurface(id);
        if (s && s->window) s->window->hide();
    });
}

void engine_set_geometry(uint32_t id, int x, int y, int width, int height)
{
    runOnMain([id, x, y, width, height]() {
        Surface *s = findSurface(id);
        if (s && s->window) s->window->setGeometry(x, y, width, height);
    });
}

void engine_set_window_type(uint32_t id, const char *type)
{
    (void)id;
    (void)type;
}

void engine_set_layer(uint32_t id, int layer)
{
    runOnMain([id, layer]() {
        Surface *s = findSurface(id);
        if (!s || !s->window) return;
        if (layer >= 3) {
            applyX11State(s->window, "_NET_WM_STATE_ABOVE", true);
            applyX11State(s->window, "_NET_WM_STATE_BELOW", false);
        } else if (layer <= 0) {
            applyX11State(s->window, "_NET_WM_STATE_BELOW", true);
            applyX11State(s->window, "_NET_WM_STATE_ABOVE", false);
        } else {
            applyX11State(s->window, "_NET_WM_STATE_ABOVE", false);
            applyX11State(s->window, "_NET_WM_STATE_BELOW", false);
        }
        applyX11WindowType(s->window, s->kind.toUtf8().constData());
    });
}

void engine_set_skip_taskbar(uint32_t id, int skip)
{
    runOnMain([id, skip]() {
        Surface *s = findSurface(id);
        if (!s || !s->window) return;
        applyX11State(s->window, "_NET_WM_STATE_SKIP_TASKBAR", skip != 0);
    });
}

void engine_eval_js(uint32_t id, const char *script)
{
    if (!script) return;
    QString code = QString::fromUtf8(script);
    runOnMain([id, code]() {
        Surface *s = findSurface(id);
        if (s && s->view && s->view->page() && s->view->page()->mainFrame())
            s->view->page()->mainFrame()->evaluateJavaScript(code);
    });
}

int engine_bind_bridge(uint32_t id, okde_engine_rpc_fn rpc, void *userdata)
{
    int rc = -1;
    runOnMain([&]() {
        Surface *s = findSurface(id);
        if (!s || !s->bridge) return;
        s->bridge->configure(id, rpc, userdata);
        rc = 0;
    });
    return rc;
}

void engine_open_devtools(uint32_t id)
{
    runOnMain([id]() {
        Surface *s = findSurface(id);
        if (s && s->view && s->view->page())
            s->view->page()->triggerAction(QWebPage::InspectElement);
    });
}

const struct okde_engine_ops g_ops = {
    OKDE_ENGINE_ABI_VERSION,
    "qtwebkit",
    "qtwebkit5",
    engine_init,
    engine_shutdown,
    engine_run,
    engine_quit,
    engine_create_surface,
    engine_destroy_surface,
    engine_show_surface,
    engine_hide_surface,
    engine_set_geometry,
    engine_set_window_type,
    engine_set_layer,
    engine_set_skip_taskbar,
    engine_eval_js,
    engine_bind_bridge,
    engine_open_devtools
};

} // namespace

extern "C" OKDE_ENGINE_EXPORT const struct okde_engine_ops *okde_engine_get_ops(void)
{
    return &g_ops;
}

#include "qtwebkit_plugin.moc"