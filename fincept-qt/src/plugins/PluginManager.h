#pragma once
// PluginManager — finds, checks, approves and loads plugins.
//
// Order of trust: a file in the one plugins folder → its embedded metadata is
// read (no code runs) → the user enables it, which records the SHA-256 they were
// shown → at the next start the file is checked and hashed again immediately
// before it is loaded. A library is never unloaded.
//
// A crash while a plugin loads or builds a screen leaves a lock file behind
// (<state dir>/plugin-loading/<file>.lock); the next start finds it stale and
// skips that file until the user enables it again.

#include "plugin_api/PluginApi.h"
#include "plugins/PluginMetadata.h"

#include <QHash>
#include <QList>
#include <QString>

#include <functional>
#include <memory>

namespace fincept::plugins {

enum class PluginState {
    Rejected,      ///< never loadable as it is (link, bad metadata, clash); see error
    NeedsApproval, ///< new: the user has not enabled it
    Changed,       ///< enabled once, but the file is different now
    Crashed,       ///< the terminal died loading it
    Enabled,       ///< enabled, not loaded in this run
    Loaded,        ///< running
    Failed,        ///< enabled, but loading it did not work; see error
    Unknown,       ///< the approval record cannot be read: nothing is loaded
};

struct PluginEntry {
    QString file_name;
    QString path;
    QString sha256;
    PluginMetadata meta;
    PluginState state = PluginState::Rejected;
    QString error;
    bool approved = false; ///< there is an approval on record for this file name
};

/// A screen of an approved plugin that is not running: its panels are kept.
struct HeldScreen {
    ScreenMeta screen;
    PluginState state; ///< Enabled here means "started without plugins"
    QString error;
};

/// The services object a plugin is given; owned by the manager.
class OwnedHostServices : public plugin::IHostServices {
  public:
    virtual ~OwnedHostServices() = default;
};

class PluginManager {
  public:
    struct Config {
        QString plugin_dir;
        QString state_dir;  ///< where the crash markers go (plugin-loading/)
        /// True for a screen id the terminal itself answers.
        std::function<bool(const QString&)> screen_reserved;
        std::function<std::unique_ptr<OwnedHostServices>(const QString& plugin_id)> make_host;
    };

    explicit PluginManager(Config config);
    ~PluginManager();

    /// What is in the folder now. Reads metadata only: no plugin code runs.
    QList<PluginEntry> scan() const;

    /// Once, at start: scan, then load what is enabled and unchanged.
    /// `load_nothing` (--no-plugins) only scans.
    void load_enabled(bool load_nothing = false);

    /// After load_enabled(): the screens of approved files that are not loaded
    /// (changed, crashed, failed, or started without plugins). Metadata only.
    QList<HeldScreen> held_screens() const;

    /// scan() with this run's outcome (Loaded / Failed) laid over it — what the
    /// Settings section lists.
    QList<PluginEntry> current() const;

    /// Non-empty when the approval record cannot be read or written; enable()
    /// and disable() then refuse rather than write over it.
    QString record_error() const;

    /// Records the user's approval of exactly `entry.sha256` (what they were
    /// shown). Takes effect at the next start.
    bool enable(const PluginEntry& entry, QString* error);
    bool disable(const QString& file_name, QString* error);

    /// Screens of the loaded plugins.
    QList<ScreenMeta> loaded_screens() const;
    /// nullptr with `*error` when no loaded plugin has the screen or it fails.
    QWidget* create_screen(const QString& screen_id, QWidget* parent, QString* error);

    QString plugin_dir() const { return config_.plugin_dir; }

  private:
    struct Loaded {
        PluginEntry entry;
        plugin::IFinceptPlugin* instance = nullptr;
    };

    QString marker_path(const QString& file_name) const;
    void collect_crashes();
    QString record_write_error_; ///< a crash could not be recorded: nothing loads
    void load(PluginEntry& entry);

    Config config_;
    QList<PluginEntry> started_; ///< the outcome of load_enabled()
    QList<Loaded> loaded_;
    QList<OwnedHostServices*> hosts_;
};

} // namespace fincept::plugins
