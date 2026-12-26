#include "plugins/PluginHost.h"

#include "app/DockInstanceGuard.h"
#include "app/DockScreenRouter.h"
#include "app/ScreenAliases.h"
#include "auth/AuthManager.h"
#include "core/command/CommandSeed.h"
#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "plugins/HostServicesImpl.h"
#include "plugins/PluginScreens.h"
#include "plugins/PluginStateView.h"
#include "screens/common/IStatefulScreen.h"
#include "services/llm/LlmService.h"
#include "services/llm/ModelRouter.h"
#include "services/llm/ProviderCatalog.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/secure/SecureStorage.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QUuid>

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

// ── plugin::IAgent: one request to the terminal's AI model ───────────────────

/// Codex's chat call keeps a shell (in a read-only sandbox), so it is not "no
/// tools" and never answers a plugin.
constexpr const char* kPluginHostNoHarness = "codex";

/// Who would answer: AI Chat's model, as the user chose it. `left_out` says that
/// the user's first choice was passed over for the reason above.
ai_chat::ModelChoice plugin_host_agent_choice(bool* left_out = nullptr) {
    const auto chain =
        ai_chat::ModelRouter::instance().resolve_chain(QString::fromLatin1(ai_chat::kFeatureAiChat));
    for (const ai_chat::ModelChoice& choice : chain) {
        if (choice.harness_id != QLatin1String(kPluginHostNoHarness)) {
            if (left_out)
                *left_out = chain.first().harness_id == QLatin1String(kPluginHostNoHarness);
            return choice;
        }
    }
    ai_chat::ModelChoice fincept;
    fincept.label = QStringLiteral("Fincept LLM");
    return fincept;
}

bool plugin_host_agent_available(QString* why_not) {
    const auto no = [why_not](const QString& why) {
        if (why_not)
            *why_not = why;
        return false;
    };
    const ai_chat::ModelChoice choice = plugin_host_agent_choice();
    if (choice.is_fincept()) {
        const auto& auth = auth::AuthManager::instance();
        if (!auth.is_authenticated() || auth.fincept_api_key().isEmpty())
            return no(QStringLiteral("Sign in to your Fincept account, or choose another model in Settings > LLM "
                                     "Configuration."));
    } else if (!choice.is_harness() &&
               ai_chat::ProviderCatalog::is_blocked(choice.provider,
                                                    choice.profile_id.isEmpty()
                                                        ? ai_chat::LlmService::instance().active_base_url()
                                                        : QString())) {
        return no(QStringLiteral("No usable AI model is configured: choose one in Settings > LLM Configuration."));
    }
    return true;
}

QString plugin_host_agent_model() {
    return plugin_host_agent_available(nullptr) ? plugin_host_agent_choice().label : QString();
}

/// One plain request: no tools, no history, no memory, and the plugin's
/// instructions as the whole system prompt. It takes a chat session id of its own
/// only to be cancellable.
std::function<void()> plugin_host_agent_start(const plugin::AgentRequest& request,
                                              std::function<void(const plugin::AgentReply&)> done) {
    using ai_chat::LlmService;
    auto& llm = LlmService::instance();
    const QString session = QStringLiteral("plugin-") + QUuid::createUuid().toString(QUuid::WithoutBraces);

    bool left_out = false;
    const ai_chat::ModelChoice choice = plugin_host_agent_choice(&left_out);
    const QString left_out_notice =
        left_out ? QStringLiteral("Codex cannot answer without tools — answered by %1").arg(choice.label) : QString();

    auto* listener = new QObject(&llm);
    QObject::connect(&llm, &LlmService::finished_streaming, listener,
                     [session, left_out_notice, listener, done = std::move(done)](const ai_chat::LlmResponse& r) {
                         if (r.origin_session_id != session)
                             return;
                         plugin::AgentReply reply;
                         reply.ok = r.success && !r.content.trimmed().isEmpty();
                         reply.cancelled = r.cancelled;
                         if (reply.ok)
                             reply.text = r.content;
                         else if (!r.unavailable_notice.isEmpty())
                             reply.error = r.unavailable_notice;
                         else
                             reply.error = r.error.isEmpty() ? QStringLiteral("The model returned an empty answer.")
                                                             : r.error;
                         reply.model = !r.fallback_notice.isEmpty() ? r.fallback_notice
                                       : !left_out_notice.isEmpty() ? left_out_notice
                                       : !r.route_label.isEmpty()   ? r.route_label
                                                                    : r.model;
                         listener->deleteLater();
                         done(reply);
                     });

    ai_chat::ChatRoute route;
    route.skip_harness = QString::fromLatin1(kPluginHostNoHarness);
    route.system_prompt = request.instructions;
    route.text_only = true;
    llm.chat_streaming(
        request.prompt, {}, [](const QString&, bool) {}, LlmService::ToolPolicy::None, session, route);
    return [session]() { LlmService::instance().cancel_active_request(session); };
}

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
        if (auto* screen = dynamic_cast<screens::IStatefulScreen*>(plugin_screen_containing(w)))
            ScreenStateManager::instance().notify_changed(screen);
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
    b.state_view = [](QWidget* parent) -> plugin::IStateView* { return make_plugin_state_view(parent); };
    b.agent_available = plugin_host_agent_available;
    b.agent_model = plugin_host_agent_model;
    b.agent_start = plugin_host_agent_start;
    return b;
}

/// Screen ids the terminal answers itself: everything command search or the
/// router's title table knows, and the aliases.
bool plugin_host_screen_reserved(const QString& id) {
    // Plugin screens, loaded or held, are in the same tables by now; they are not the terminal's.
    for (const ScreenMeta& s : g_plugin_manager->loaded_screens()) {
        if (s.id == id)
            return false;
    }
    for (const HeldScreen& h : g_plugin_manager->held_screens()) {
        if (h.screen.id == id)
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
    config.state_dir = AppPaths::root();
    config.screen_reserved = plugin_host_screen_reserved;
    config.make_host = [backends = plugin_host_backends()](const QString& id) {
        return make_host_services(id, backends);
    };
    // Never destroyed: plugins hold pointers into it until the process ends.
    g_plugin_manager = new PluginManager(std::move(config));
    if (g_plugins_disabled)
        LOG_INFO("Plugins", "Started without plugins");
    // Metadata is checked before loading, so the reserved ids above are the
    // terminal's alone: plugin screens are added to the tables only now.
    g_plugin_manager->load_enabled(g_plugins_disabled);
    for (const ScreenMeta& s : g_plugin_manager->loaded_screens()) {
        command::seed::add_screen({s.id, s.title, s.aliases, s.keywords, s.description});
        if (s.multi_instance)
            dock_instance::plugin_multi_instance_types() << s.id;
    }
    // Held screens get a title for their tab, not a menu or search entry.
    for (const HeldScreen& h : g_plugin_manager->held_screens()) {
        command::seed::add_screen_title(h.screen.id, h.screen.title);
        if (h.screen.multi_instance)
            dock_instance::plugin_multi_instance_types() << h.screen.id;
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
    register_plugin_screens(*g_plugin_manager, router->all_screen_ids(),
                            [router](const QString& id, std::function<QWidget*(QWidget*)> factory) {
                                router->register_factory(id, std::move(factory));
                            });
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
