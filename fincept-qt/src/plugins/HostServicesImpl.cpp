#include "plugins/HostServicesImpl.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>

namespace fincept::plugins {

QString plugin_setting_key(const QString& plugin_id, const QString& key) {
    return QStringLiteral("plugin.") + plugin_id + QLatin1Char('.') + key;
}

QString plugin_secret_key(const QString& plugin_id, const QString& key) {
    return QStringLiteral("plugin:") + plugin_id + QLatin1Char(':') + key;
}

namespace {

/// A network manager of the plugin's own, never the terminal's HttpClient: that
/// one attaches the user's Fincept credentials to Fincept addresses. Cookies are
/// per plugin too.
class PluginHttp final : public plugin::IHttp {
  public:
    void send(const plugin::HttpRequest& request, const QObject* context, plugin::HttpCallback callback) override {
        if (!context || !callback)
            return;
        const QString scheme = request.url.scheme();
        if (!request.url.isValid() || request.url.host().isEmpty() ||
            (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
            QTimer::singleShot(0, context, [callback = std::move(callback)]() {
                plugin::HttpReply reply;
                reply.error = QStringLiteral("Invalid URL: only absolute http:// and https:// addresses are sent.");
                callback(reply);
            });
            return;
        }
        QNetworkRequest r(request.url);
        r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("FinceptTerminal-Plugin/1"));
        r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, request.follow_redirects
                                                                     ? QNetworkRequest::NoLessSafeRedirectPolicy
                                                                     : QNetworkRequest::ManualRedirectPolicy);
        r.setTransferTimeout(request.timeout_ms > 0 ? request.timeout_ms : 20000);
        for (const auto& h : request.headers)
            r.setRawHeader(h.first, h.second);
        QNetworkReply* reply = nam_.sendCustomRequest(r, request.method, request.body);
        QObject::connect(reply, &QNetworkReply::finished, &nam_,
                         [reply, guard = QPointer<const QObject>(context), callback = std::move(callback)]() {
                             reply->deleteLater();
                             if (!guard)
                                 return;
                             plugin::HttpReply out;
                             out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                             out.body = reply->readAll();
                             for (const auto& pair : reply->rawHeaderPairs())
                                 out.headers.append({pair.first, pair.second});
                             if (reply->error() != QNetworkReply::NoError)
                                 out.error = reply->errorString();
                             else if (out.status >= 300 && out.status < 400 && out.status != 304)
                                 out.error = QStringLiteral("The server answered with a redirect, which is not followed.");
                             callback(out);
                         });
    }

  private:
    QNetworkAccessManager nam_;
};

class PluginStoreView final : public plugin::IStore {
  public:
    using Read = std::function<plugin::Stored(const QString&)>;
    using Write = std::function<bool(const QString&, const QString&, QString*)>;
    using Remove = std::function<bool(const QString&, QString*)>;

    PluginStoreView(std::function<QString(const QString&)> name, Read read, Write write, Remove remove)
        : name_(std::move(name)), read_(std::move(read)), write_(std::move(write)), remove_(std::move(remove)) {}

    plugin::Stored read(const QString& key) override {
        if (key.isEmpty() || !read_)
            return {plugin::Stored::Status::Failed, {}, QStringLiteral("Empty key.")};
        return read_(name_(key));
    }
    bool write(const QString& key, const QString& value, QString* error) override {
        return !key.isEmpty() && write_ && write_(name_(key), value, error);
    }
    bool remove(const QString& key, QString* error) override {
        return !key.isEmpty() && remove_ && remove_(name_(key), error);
    }

  private:
    std::function<QString(const QString&)> name_;
    Read read_;
    Write write_;
    Remove remove_;
};

class PluginLog final : public plugin::ILog {
  public:
    PluginLog(QString id, std::function<void(plugin::LogLevel, const QString&, const QString&)> sink)
        : id_(std::move(id)), sink_(std::move(sink)) {}
    void write(plugin::LogLevel level, const QString& message) override {
        if (sink_)
            sink_(level, id_, message);
    }

  private:
    QString id_;
    std::function<void(plugin::LogLevel, const QString&, const QString&)> sink_;
};

class PluginScreenStateView final : public plugin::IScreenState {
  public:
    explicit PluginScreenStateView(std::function<void(QWidget*)> fn) : fn_(std::move(fn)) {}
    void changed(QWidget* screen) override {
        if (screen && fn_)
            fn_(screen);
    }

  private:
    std::function<void(QWidget*)> fn_;
};

class HostServices final : public OwnedHostServices {
  public:
    HostServices(const QString& id, const HostBackends& b)
        : id_(id),
          settings_([id](const QString& key) { return plugin_setting_key(id, key); }, b.setting_read,
                    [write = b.setting_write, id](const QString& key, const QString& value, QString* error) {
                        return write && write(key, value, QStringLiteral("plugin.") + id, error);
                    },
                    b.setting_remove),
          secrets_([id](const QString& key) { return plugin_secret_key(id, key); }, b.secret_read, b.secret_write,
                   b.secret_remove),
          theme_(b.theme), state_(b.state_changed), log_(id, b.log), state_view_(b.state_view) {}

    QString plugin_id() const override { return id_; }
    plugin::IHttp& http() override { return http_; }
    plugin::IStore& settings() override { return settings_; }
    plugin::IStore& secrets() override { return secrets_; }
    plugin::ITheme& theme() override { return *theme_; }
    plugin::IScreenState& screen_state() override { return state_; }
    plugin::ILog& log() override { return log_; }
    plugin::IStateView* create_state_view(QWidget* parent) override {
        return state_view_ ? state_view_(parent) : nullptr;
    }
    void* query_service(const char*) override { return nullptr; }

  private:
    QString id_;
    PluginHttp http_;
    PluginStoreView settings_;
    PluginStoreView secrets_;
    plugin::ITheme* theme_;
    PluginScreenStateView state_;
    PluginLog log_;
    std::function<plugin::IStateView*(QWidget*)> state_view_;
};

} // namespace

std::unique_ptr<OwnedHostServices> make_host_services(const QString& plugin_id, const HostBackends& backends) {
    return std::make_unique<HostServices>(plugin_id, backends);
}

} // namespace fincept::plugins
