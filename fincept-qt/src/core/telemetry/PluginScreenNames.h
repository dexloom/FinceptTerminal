#pragma once
// PluginScreenNames — a plugin screen's id names software the user installed,
// which the usage report must not carry. plugins::PluginManager marks every id a
// file in the plugins folder declares; UsageReporter reports them all under one
// fixed key. Thread-safe.

#include <QString>

namespace fincept::telemetry {

inline constexpr const char* kPluginScreenKey = "plugin";

void mark_plugin_screen(const QString& screen_id);

/// The screen type `screen_id` ("<base>#dup<N>" is its base) as it may leave the
/// machine: kPluginScreenKey for a plugin screen.
QString reportable_screen_id(const QString& screen_id);

/// The `where` of a ui_stall report from UiStallMonitor's context ("screen=<id>").
QString reportable_stall_where(const QString& context);

} // namespace fincept::telemetry
