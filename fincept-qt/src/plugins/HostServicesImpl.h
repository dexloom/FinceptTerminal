#pragma once
// HostServicesImpl — the host side of plugin_api/HostServices.h. Qt only: what
// belongs to the terminal (database, secure store, theme, screen state, log)
// comes in through HostBackends, so this is testable on its own and is the one
// place where a plugin's keys are prefixed with its id.

#include "plugin_api/AgentService.h"
#include "plugin_api/HostServices.h"
#include "plugins/PluginManager.h"

#include <functional>
#include <memory>

namespace fincept::plugins {

struct HostBackends {
    std::function<plugin::Stored(const QString& key)> setting_read;
    std::function<bool(const QString& key, const QString& value, const QString& category, QString* error)> setting_write;
    std::function<bool(const QString& key, QString* error)> setting_remove;
    std::function<plugin::Stored(const QString& key)> secret_read;
    std::function<bool(const QString& key, const QString& value, QString* error)> secret_write;
    std::function<bool(const QString& key, QString* error)> secret_remove;
    plugin::ITheme* theme = nullptr; ///< shared by all plugins; outlives them
    std::function<void(QWidget*)> state_changed;
    std::function<void(plugin::LogLevel, const QString& plugin_id, const QString& message)> log;
    std::function<plugin::IStateView*(QWidget* parent)> state_view;
    // plugin::IAgent (one AI request), offered to plugins only when all three are set.
    std::function<bool(QString* why_not)> agent_available;
    std::function<QString()> agent_model;
    /// Starts a run and returns what stops it. `done` is called at most once, on
    /// the GUI thread, possibly before this returns; the timeout, the caller's
    /// context and the ownership of ids are handled on this side.
    std::function<std::function<void()>(const plugin::AgentRequest& request,
                                        std::function<void(const plugin::AgentReply&)> done)>
        agent_start;
};

/// The stored names of a plugin's keys. Plugin ids hold neither '.' nor ':'.
QString plugin_setting_key(const QString& plugin_id, const QString& key);
QString plugin_secret_key(const QString& plugin_id, const QString& key);

std::unique_ptr<OwnedHostServices> make_host_services(const QString& plugin_id, const HostBackends& backends);

} // namespace fincept::plugins
