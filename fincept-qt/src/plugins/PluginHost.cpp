#include "plugins/PluginHost.h"

#include "app/DockInstanceGuard.h"
#include "app/DockScreenRouter.h"
#include "app/ScreenAliases.h"
#include "core/command/CommandSeed.h"
#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "plugins/HostServicesImpl.h"
#include "screens/common/IStatefulScreen.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/secure/SecureStorage.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"

#include <QCoreApplication>
#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

namespace fincept::plugins {

namespace {

PluginManager* g_plugin_manager = nullptr;
bool g_plugins_disabled = false;

class PluginHostTheme final : public plugin::ITheme {
  public:
    QColor color(const QString& token) const override {
        using Field = const char* ui::ThemeTokens::*;
        using T = ui::ThemeTokens;
        static const QHash<QString, Field> fields = {
            {"bg_base", &T::bg_base},           {"bg_surface", &T::bg_surface},
            {"bg_raised", &T::bg_raised},       {"bg_hover", &T::bg_hover},
            {"border_dim", &T::border_dim},     {"border_med", &T::border_med},
            {"border_bright", &T::border_bright}, {"text_primary", &T::text_primary},
            {"text_secondary", &T::text_secondary}, {"text_tertiary", &T::text_tertiary},
            {"text_dim", &T::text_dim},         {"accent", &T::accent},
            {"accent_dim", &T::accent_dim},     {"text_on_accent", &T::text_on_accent},
            {"positive", &T::positive},         {"negative", &T::negative},
            {"warning", &T::warning},           {"info", &T::info},
            {"cyan", &T::cyan},                 {"success", &T::success},
            {"danger", &T::danger},             {"accent_bg", &T::accent_bg},
            {"positive_bg", &T::positive_bg},   {"negative_bg", &T::negative_bg},
            {"row_alt", &T::row_alt},
        };
        const auto it = fields.constFind(token);
        if (it == fields.constEnd())
            return {};
        return QColor(ui::ThemeManager::instance().tokens().*(it.value()));
    }
    QColor chart_color(int index) const override { return ui::colors::chart_color(index); }
    bool is_dark() const override { return ui::ThemeManager::instance().is_dark(); }
    QFont font(int offset) const override { return ui::fonts::font(offset); }
    QString css_px(int offset) const override { return ui::fonts::px(offset); }
    void on_changed(const QObject* context, std::function<void()> fn) override {
        if (!context || !fn)
            return;
        QObject::connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, context,
                         [fn = std::move(fn)](const ui::ThemeTokens&) { fn(); });
    }
};

class PluginHostStateView final : public QWidget, public plugin::IStateView {
  public:
    explicit PluginHostStateView(QWidget* parent) : QWidget(parent), state_(new ui::EmptyState(this)) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(state_);
        connect(state_, &ui::EmptyState::primary_clicked, this, [this]() { press(true); });
        connect(state_, &ui::EmptyState::secondary_clicked, this, [this]() { press(false); });
    }
    QWidget* widget() override { return this; }
    void show_loading(const QString& title) override {
        ui::EmptyState::Spec spec;
        spec.glyph = QStringLiteral("…");
        spec.title = title;
        spec.illustration = true;
        state_->apply(spec);
    }
    void show_empty(const QString& title, const QString& message) override {
        state_->apply(ui::EmptyState::no_data_spec(title, message));
    }
    void show_message(const QString& title, const QString& message, const QString& primary, const QString& secondary,
                      const QString& details) override {
        ui::EmptyState::Spec spec = ui::EmptyState::error_spec(message, title, primary, details);
        spec.primary = primary; // error_spec() fills in RETRY for an empty label
        spec.secondary = secondary;
        state_->apply(spec);
    }
    void on_button(std::function<void(bool)> fn) override { handler_ = std::move(fn); }

  private:
    void press(bool primary) {
        const auto handler = handler_; // the handler may replace itself
        if (handler)
            handler(primary);
    }
    ui::EmptyState* state_;
    std::function<void(bool)> handler_;
};

/// What the router gets for a plugin screen: a built-in kind of stateful screen
/// around the plugin's widget.
class PluginScreenWidget final : public QWidget, public screens::IStatefulScreen {
  public:
    PluginScreenWidget(const QString& screen_id, QWidget* parent) : QWidget(parent), id_(screen_id) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        QString error;
        content_ = g_plugin_manager->create_screen(screen_id, this, &error);
        if (!content_) {
            auto* label = new QLabel(error, this);
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            label->setAlignment(Qt::AlignCenter);
            content_ = label;
        }
        layout->addWidget(content_);
    }
    void restore_state(const QVariantMap& state) override {
        if (auto* s = qobject_cast<plugin::IPluginScreen*>(content_.data()))
            s->restore_state(state);
    }
    QVariantMap save_state() const override {
        auto* s = qobject_cast<plugin::IPluginScreen*>(content_.data());
        return s ? s->save_state() : QVariantMap{};
    }
    QString state_key() const override { return id_; }
    int state_version() const override {
        auto* s = qobject_cast<plugin::IPluginScreen*>(content_.data());
        return s ? s->state_version() : 1;
    }

  private:
    QString id_;
    QPointer<QWidget> content_;
};

HostBackends plugin_host_backends() {
    using plugin::Stored;
    static PluginHostTheme theme;
    HostBackends b;
    b.theme = &theme;
    b.setting_read = [](const QString& key) -> Stored {
        const QString absent = QStringLiteral("\x1f-absent");
        const auto r = SettingsRepository::instance().get(key, absent);
        if (r.is_err())
            return {Stored::Status::Failed, {}, QString::fromStdString(r.error())};
        if (r.value() == absent) // get() also answers this for a stored empty string
            return {Stored::Status::Missing, {}, {}};
        return {Stored::Status::Found, r.value(), {}};
    };
    const auto done = [](const Result<void>& r, QString* error) {
        if (r.is_err() && error)
            *error = QString::fromStdString(r.error());
        return r.is_ok();
    };
    b.setting_write = [done](const QString& key, const QString& value, const QString& category, QString* error) {
        return done(SettingsRepository::instance().set(key, value, category), error);
    };
    b.setting_remove = [done](const QString& key, QString* error) {
        return done(SettingsRepository::instance().remove(key), error);
    };
    b.secret_read = [](const QString& key) -> Stored {
        const SecretRead r = SecureStorage::instance().read(key);
        if (r.found())
            return {Stored::Status::Found, r.value, {}};
        if (r.is_not_found())
            return {Stored::Status::Missing, {}, {}};
        return {Stored::Status::Failed, {}, r.reason()};
    };
    b.secret_write = [done](const QString& key, const QString& value, QString* error) {
        return done(SecureStorage::instance().store_verified(key, value), error);
    };
    b.secret_remove = [done](const QString& key, QString* error) {
        return done(SecureStorage::instance().remove(key), error);
    };
    b.state_changed = [](QWidget* w) {
        for (; w; w = w->parentWidget()) {
            if (auto* screen = dynamic_cast<PluginScreenWidget*>(w)) {
                ScreenStateManager::instance().notify_changed(screen);
                return;
            }
        }
    };
    b.log = [](plugin::LogLevel level, const QString& id, const QString& message) {
        const QString line = id + QStringLiteral(": ") + message;
        switch (level) {
            case plugin::LogLevel::Debug:
                LOG_DEBUG("Plugin", line);
                break;
            case plugin::LogLevel::Info:
                LOG_INFO("Plugin", line);
                break;
            case plugin::LogLevel::Warn:
                LOG_WARN("Plugin", line);
                break;
            case plugin::LogLevel::Error:
                LOG_ERROR("Plugin", line);
                break;
        }
    };
    b.state_view = [](QWidget* parent) -> plugin::IStateView* { return new PluginHostStateView(parent); };
    return b;
}

/// Screen ids the terminal answers itself: everything command search or the
/// router's title table knows, and the aliases.
bool plugin_host_screen_reserved(const QString& id) {
    // Screens of loaded plugins are in the same tables by now; they are not the terminal's.
    for (const ScreenMeta& s : g_plugin_manager->loaded_screens()) {
        if (s.id == id)
            return false;
    }
    return screen_alias::is_alias(id) || id == QLatin1String("chat_mode") ||
           !command::seed::screen_title(id).isEmpty() || DockScreenRouter::title_for_id(id) != id;
}

} // namespace

void start(int argc, char* argv[]) {
    if (g_plugin_manager)
        return;
    g_plugins_disabled = qEnvironmentVariableIsSet("FINCEPT_NO_PLUGINS");
    for (int i = 1; i < argc; ++i)
        g_plugins_disabled = g_plugins_disabled || qstrcmp(argv[i], "--no-plugins") == 0;

    PluginManager::Config config;
    config.plugin_dir = AppPaths::root() + QStringLiteral("/plugins");
    config.state_file = AppPaths::root() + QStringLiteral("/plugin-approvals.json");
    config.screen_reserved = plugin_host_screen_reserved;
    config.make_host = [backends = plugin_host_backends()](const QString& id) {
        return make_host_services(id, backends);
    };
    // Never destroyed: plugins hold pointers into it until the process ends.
    g_plugin_manager = new PluginManager(std::move(config));
    if (g_plugins_disabled) {
        LOG_INFO("Plugins", "Started without plugins");
        return;
    }
    // Metadata is checked before loading, so the reserved ids above are the
    // terminal's alone: plugin screens are added to the tables only now.
    g_plugin_manager->load_enabled();
    for (const ScreenMeta& s : g_plugin_manager->loaded_screens()) {
        command::seed::add_screen({s.id, s.title, s.aliases, s.keywords, s.description});
        if (s.multi_instance)
            dock_instance::plugin_multi_instance_types() << s.id;
    }
}

PluginManager* manager() {
    return g_plugin_manager;
}

bool disabled_for_this_run() {
    return g_plugins_disabled;
}

void register_screens(DockScreenRouter* router) {
    if (!g_plugin_manager || !router)
        return;
    const QStringList taken = router->all_screen_ids();
    for (const ScreenMeta& s : g_plugin_manager->loaded_screens()) {
        if (taken.contains(s.id)) {
            LOG_WARN("Plugins", QStringLiteral("Screen id already registered, plugin screen skipped: %1").arg(s.id));
            continue;
        }
        router->register_factory(s.id, [id = s.id](QWidget* parent) { return new PluginScreenWidget(id, parent); });
    }
}

void append_menu(QMenu* root, const std::function<QMenu*(const QString&)>& add_submenu,
                 const std::function<void(QMenu*, const QString&, const QString&)>& add_screen) {
    if (!g_plugin_manager)
        return;
    for (const ScreenMeta& s : g_plugin_manager->loaded_screens()) {
        // A built-in group by its English name, as the menu shows it now.
        const QString shown =
            QCoreApplication::translate("fincept::ui::ToolBar", s.menu_group.toUtf8().constData());
        QMenu* menu = nullptr;
        for (QAction* a : root->actions()) {
            if (a->menu() && a->menu()->title().replace(QLatin1String("&&"), QLatin1String("&"))
                                     .compare(shown, Qt::CaseInsensitive) == 0) {
                menu = a->menu();
                break;
            }
        }
        if (!menu)
            menu = add_submenu(shown);
        add_screen(menu, s.title, s.id);
    }
}

} // namespace fincept::plugins
