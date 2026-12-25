#pragma once
// PluginScreens — the widgets the router gets for plugin screen ids: the
// plugin's own screen inside a stateful wrapper, or, for an approved plugin that
// is not running, a placeholder that keeps the panel's place in saved layouts.

#include "plugins/PluginManager.h"

#include <QStringList>
#include <QWidget>

#include <functional>

namespace fincept::plugins {

using RegisterScreen = std::function<void(const QString& id, std::function<QWidget*(QWidget*)> factory)>;

/// A factory for every loaded and held screen whose id is not in `taken`.
/// `manager` must outlive the factories.
void register_plugin_screens(PluginManager& manager, const QStringList& taken, const RegisterScreen& add);

/// The wrapper (an IStatefulScreen) containing `w`, or nullptr. A placeholder is
/// deliberately not one: nothing ever saves over the plugin's state.
QWidget* plugin_screen_containing(QWidget* w);

} // namespace fincept::plugins
