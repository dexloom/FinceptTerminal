#pragma once
// HostServices — everything a Fincept Terminal plugin may ask of the terminal.
//
// Self-contained: Qt and the C++ standard library only. A plugin calls the host
// ONLY through the virtual interfaces below and never links to a terminal
// symbol, so a terminal update that leaves this API alone does not break it (as
// long as Qt stays compatible: Qt refuses a plugin built with a newer minor
// version than the terminal's). Build with the same compiler family / C++
// standard library as the terminal: std::function crosses the boundary.
//
// API version 1 is not frozen yet: it freezes at its first release, because
// moving a real screen onto it may still show gaps. From then on no member is
// added to, removed from or reordered in these classes and structs; additions
// arrive as new interfaces obtained through IHostServices::query_service(),
// which returns nullptr on a terminal that does not have them, and an
// incompatible change raises the major version (PluginApi.h).
//
// Threads: every method is called on, and every callback runs on, the GUI thread.
// Ownership: every interface pointer is the host's and lives as long as the
// application; a plugin never deletes one.

#include <QByteArray>
#include <QColor>
#include <QFont>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <functional>

namespace fincept::plugin {

// ── HTTP ─────────────────────────────────────────────────────────────────────

using HttpHeaders = QList<QPair<QByteArray, QByteArray>>;

struct HttpRequest {
    QByteArray method = "GET";
    QUrl url;            ///< absolute http:// or https:// only
    HttpHeaders headers; ///< sent as given; the terminal adds none of its own credentials
    QByteArray body;
    /// false: a redirect is not followed — the 3xx answer is the reply, with
    /// ok() false. Use it whenever a header or the query must not reach any
    /// address but `url`. When true, https never redirects to http.
    bool follow_redirects = true;
    int timeout_ms = 20000;
};

struct HttpReply {
    int status = 0;     ///< HTTP status; 0 = no answer (DNS, refused, TLS, timeout, bad URL)
    QByteArray body;    ///< also filled for HTTP errors
    HttpHeaders headers;
    QString error;      ///< empty on success
    bool ok() const { return error.isEmpty() && status >= 200 && status < 300; }
    QByteArray header(const QByteArray& name) const {
        for (const auto& h : headers) {
            if (h.first.compare(name, Qt::CaseInsensitive) == 0)
                return h.second;
        }
        return {};
    }
};

using HttpCallback = std::function<void(const HttpReply&)>;

class IHttp {
  public:
    /// `context` scopes the callback: once it is destroyed the callback never
    /// runs. It must not be null — pass `this`. The callback always runs later,
    /// never from inside send().
    virtual void send(const HttpRequest& request, const QObject* context, HttpCallback callback) = 0;

    void get(const QUrl& url, const HttpHeaders& headers, const QObject* context, HttpCallback callback) {
        HttpRequest r;
        r.url = url;
        r.headers = headers;
        send(r, context, std::move(callback));
    }
    void post(const QUrl& url, const HttpHeaders& headers, const QByteArray& body, const QObject* context,
              HttpCallback callback) {
        HttpRequest r;
        r.method = "POST";
        r.url = url;
        r.headers = headers;
        r.body = body;
        send(r, context, std::move(callback));
    }

  protected:
    ~IHttp() = default;
};

// ── Settings and secrets ─────────────────────────────────────────────────────

/// One read. "Missing" and "Failed" are different: after Failed the stored value
/// is unknown, so do not treat it as the default and never write a default back.
struct Stored {
    enum class Status { Found, Missing, Failed };
    Status status = Status::Failed;
    QString value;
    QString error;
    bool found() const { return status == Status::Found; }
    bool failed() const { return status == Status::Failed; }
};

/// A plugin's own key/value store. Keys are private to the plugin: there is no
/// way through this interface to reach the terminal's or another plugin's.
class IStore {
  public:
    virtual Stored read(const QString& key) = 0;
    virtual bool write(const QString& key, const QString& value, QString* error = nullptr) = 0;
    virtual bool remove(const QString& key, QString* error = nullptr) = 0;

    /// Display paths only (see Stored).
    QString value(const QString& key, const QString& fallback = {}) {
        const Stored s = read(key);
        return s.found() ? s.value : fallback;
    }

  protected:
    ~IStore() = default;
};

// ── Theme ────────────────────────────────────────────────────────────────────

class ITheme {
  public:
    /// The colour of a theme token in the theme in effect: bg_base, bg_surface,
    /// bg_raised, bg_hover, border_dim, border_med, border_bright, text_primary,
    /// text_secondary, text_tertiary, text_dim, accent, accent_dim,
    /// text_on_accent, positive, negative, warning, info, cyan, success, danger,
    /// accent_bg, positive_bg, negative_bg, row_alt. Invalid for another name.
    virtual QColor color(const QString& token) const = 0;
    /// Series colour of multi-line / bar charts; any index (wraps).
    virtual QColor chart_color(int index) const = 0;
    virtual bool is_dark() const = 0;
    /// The user's font, `offset` px from their base size (-2 = two smaller).
    virtual QFont font(int offset = 0) const = 0;
    /// The size alone, for stylesheets: "font-size:" + css_px(-2) + "px".
    virtual QString css_px(int offset = 0) const = 0;
    /// `fn` runs after every theme / font change until `context` is destroyed.
    virtual void on_changed(const QObject* context, std::function<void()> fn) = 0;

  protected:
    ~ITheme() = default;
};

// ── Screen state ─────────────────────────────────────────────────────────────

/// A screen implements IPluginScreen (PluginApi.h) to be saved and restored.
class IScreenState {
  public:
    /// The screen's state changed: save it soon. `screen` is the widget
    /// create_screen() returned, or any child of it.
    virtual void changed(QWidget* screen) = 0;

  protected:
    ~IScreenState() = default;
};

// ── Logging ──────────────────────────────────────────────────────────────────

enum class LogLevel { Debug, Info, Warn, Error };

/// The terminal's log, tagged with the plugin id. Never pass a secret.
class ILog {
  public:
    virtual void write(LogLevel level, const QString& message) = 0;

  protected:
    ~ILog() = default;
};

// ── Loading / empty / error state ────────────────────────────────────────────

/// The terminal's own "loading / nothing here / could not load" pane.
/// The blocks drawn under a loading caption, like the layout that is coming.
enum class LoadingShape { Result, Table, Chart, Cards, Text, Form, List };

class IStateView {
  public:
    /// The pane to put in a layout. Destroying it destroys this object.
    virtual QWidget* widget() = 0;
    /// `message` is a sentence under the title (what takes long); empty = none.
    virtual void show_loading(const QString& title, const QString& message = {},
                              LoadingShape shape = LoadingShape::Result) = 0;
    virtual void show_empty(const QString& title, const QString& message) = 0;
    /// A message with up to two buttons (empty label = no button). `details`
    /// (a raw server message) is folded away.
    virtual void show_message(const QString& title, const QString& message, const QString& primary,
                              const QString& secondary = {}, const QString& details = {}) = 0;
    /// Replaces the handler of the buttons; `primary` says which was pressed.
    virtual void on_button(std::function<void(bool primary)> fn) = 0;

  protected:
    ~IStateView() = default;
};

// ── The host ─────────────────────────────────────────────────────────────────

/// One per plugin, handed to IFinceptPlugin::initialize().
class IHostServices {
  public:
    virtual QString plugin_id() const = 0;
    virtual IHttp& http() = 0;
    virtual IStore& settings() = 0; ///< plain values
    virtual IStore& secrets() = 0;  ///< encrypted at rest (tokens, keys)
    virtual ITheme& theme() = 0;
    virtual IScreenState& screen_state() = 0;
    virtual ILog& log() = 0;
    /// A new state pane owned by `parent` (nullptr when the host has none).
    virtual IStateView* create_state_view(QWidget* parent) = 0;
    /// Services added after API version 1, by IID. nullptr when unknown.
    virtual void* query_service(const char* iid) = 0;

  protected:
    ~IHostServices() = default;
};

} // namespace fincept::plugin
