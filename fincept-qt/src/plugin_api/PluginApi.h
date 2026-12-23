#pragma once
// PluginApi — what a Fincept Terminal plugin implements.
//
// A plugin is a Qt plugin (a shared library) whose root object implements
// IFinceptPlugin and embeds metadata JSON:
//
//   class MyPlugin : public QObject, public fincept::plugin::IFinceptPlugin {
//       Q_OBJECT
//       Q_PLUGIN_METADATA(IID FINCEPT_PLUGIN_IID FILE "my.json")
//       Q_INTERFACES(fincept::plugin::IFinceptPlugin)
//   ...
//
// Metadata (read without running any plugin code):
//   { "id": "my_plugin",            // ^[a-z][a-z0-9_]{1,39}$ — names its settings and secrets
//     "name": "My plugin", "version": "1.0.0", "api_version": 1,
//     "screens": [ { "id": "my_screen",     // same pattern; unique among all screens
//                    "title": "My screen",
//                    "menu_group": "Tools",  // a Navigate submenu, or a new one
//                    "description": "What it does",
//                    "aliases": ["ms"], "keywords": ["word"],
//                    "multi_instance": false } ] }
//
// A working example: fincept-qt/examples/plugins/hello.
//
// Build with hidden symbol visibility (CXX_VISIBILITY_PRESET hidden and
// VISIBILITY_INLINES_HIDDEN, as the sample does). Otherwise an inline function
// or variable of yours that has the same qualified name as one of the
// terminal's is silently replaced by the terminal's at load time.
//
// Plugins run inside the terminal with all of its rights; the API keeps an
// honest plugin independent of the terminal's internals, it is not a sandbox.

#include "HostServices.h"

#include <QVariantMap>
#include <QtPlugin>

namespace fincept::plugin {

/// Major API version. The IID below carries it too.
inline constexpr int kApiVersion = 1;

class IFinceptPlugin {
  public:
    virtual ~IFinceptPlugin() = default;

    /// Called once, before any screen. `host` stays valid until the application
    /// ends. Return false (with a reason) to stay inactive.
    virtual bool initialize(IHostServices* host, QString* error) = 0;

    /// A new widget for a screen named in the metadata, as a child of `parent`.
    virtual QWidget* create_screen(const QString& screen_id, QWidget* parent) = 0;
};

/// Optional, on a screen widget: UI state kept across sessions and layouts.
/// Declare with Q_INTERFACES(fincept::plugin::IPluginScreen). Keep the map small
/// and never put a credential in it. Call IScreenState::changed() after changes.
class IPluginScreen {
  public:
    virtual ~IPluginScreen() = default;
    virtual void restore_state(const QVariantMap& state) = 0;
    virtual QVariantMap save_state() const = 0;
    /// Raise when the keys change incompatibly; older state is then dropped.
    virtual int state_version() const { return 1; }
};

} // namespace fincept::plugin

#define FINCEPT_PLUGIN_IID "in.fincept.terminal.Plugin/1"
Q_DECLARE_INTERFACE(fincept::plugin::IFinceptPlugin, FINCEPT_PLUGIN_IID)
Q_DECLARE_INTERFACE(fincept::plugin::IPluginScreen, "in.fincept.terminal.PluginScreen/1")
