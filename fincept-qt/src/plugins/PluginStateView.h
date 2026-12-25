#pragma once
// The host's plugin::IStateView: the terminal's ui::EmptyState behind the plugin API.

#include "plugin_api/HostServices.h"

#include <QWidget>

namespace fincept::plugins {

/// A new state pane owned by `parent`.
plugin::IStateView* make_plugin_state_view(QWidget* parent);

} // namespace fincept::plugins
