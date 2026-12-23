#pragma once
// PluginHost — the terminal's side of plugins: where they live, what the host
// services are made of, and how plugin screens join the router, the Navigate
// menu and command search. With an empty or absent plugins folder every function
// here does nothing.

#include "plugins/PluginManager.h"

#include <QMenu>
#include <QString>

#include <functional>

namespace fincept {
class DockScreenRouter;
}

namespace fincept::plugins {

/// Once, after the headless self-tests and before the first window.
/// --no-plugins or FINCEPT_NO_PLUGINS loads nothing.
void start(int argc, char* argv[]);

/// The manager (nullptr before start()).
PluginManager* manager();
/// True when this run was started without plugins.
bool disabled_for_this_run();

void register_screens(DockScreenRouter* router);

/// Adds the plugin screens to the Navigate menu, under their menu groups.
void append_menu(QMenu* root, const std::function<QMenu*(const QString&)>& add_submenu,
                 const std::function<void(QMenu*, const QString&, const QString&)>& add_screen);

} // namespace fincept::plugins
