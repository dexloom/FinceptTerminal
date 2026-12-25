#include "plugins/PluginManager.h"

#include "core/logging/Logger.h"
#include "core/telemetry/PluginScreenNames.h"
#include "plugins/PluginStore.h"

#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QLockFile>
#include <QPluginLoader>

#include <exception>

namespace fincept::plugins {

namespace {
constexpr const char* kPluginTag = "Plugins";
} // namespace

PluginManager::PluginManager(Config config) : config_(std::move(config)) {}

PluginManager::~PluginManager() {
    qDeleteAll(hosts_);
}

QString PluginManager::marker_path(const QString& file_name) const {
    return config_.state_dir + QStringLiteral("/plugin-loading/") + file_name +
           QStringLiteral(".lock");
}

QList<PluginEntry> PluginManager::scan() const {
    QList<PluginEntry> out;
    const ApprovalRecord record = read_approvals();
    const Approvals& approvals = record.approvals;
    const QDir dir(config_.plugin_dir);
    // System: broken links are listed (as refused) too.
    const QStringList names = dir.entryList(QDir::Files | QDir::System, QDir::Name);
    for (const QString& name : names) {
        if (!QLibrary::isLibrary(name))
            continue;
        PluginEntry e;
        e.file_name = name;
        e.path = dir.absoluteFilePath(name);
        e.approved = approvals.approved.contains(name);
        if (!is_safe_plugin_file(e.path, config_.plugin_dir, &e.error)) {
            out << e;
            continue;
        }
        e.sha256 = file_sha256(e.path);
        QPluginLoader loader(e.path); // metaData() reads the file; it does not load it
        if (!parse_metadata(loader.metaData(), &e.meta, &e.error) || e.sha256.isEmpty()) {
            if (e.error.isEmpty())
                e.error = QStringLiteral("The file cannot be read.");
            out << e;
            continue;
        }
        for (const ScreenMeta& s : std::as_const(e.meta.screens)) {
            if (config_.screen_reserved && config_.screen_reserved(s.id)) {
                e.error = QStringLiteral("Screen id \"%1\" is already a screen of the terminal.").arg(s.id);
                break;
            }
            telemetry::mark_plugin_screen(s.id); // the terminal's own ids are never marked
        }
        if (!e.error.isEmpty()) {
            out << e;
            continue;
        }
        if (!record.readable)
            e.state = PluginState::Unknown;
        else if (!approvals.approved.contains(name))
            e.state = PluginState::NeedsApproval;
        else if (approvals.approved.value(name) != e.sha256)
            e.state = PluginState::Changed;
        else if (approvals.crashed.value(name) == e.sha256)
            e.state = PluginState::Crashed;
        else
            e.state = PluginState::Enabled;
        out << e;
    }

    // Two files claiming one plugin id or screen id: the one the user already
    // enabled keeps it; with none, or several, enabled, all of them are refused
    // (an id names a plugin's secrets, so it is never handed out by file order).
    const auto trusted = [](const PluginEntry& e) {
        return e.state == PluginState::Enabled || e.state == PluginState::Crashed;
    };
    QHash<int, QString> refused;
    for (int i = 0; i < out.size(); ++i) {
        if (out[i].state == PluginState::Rejected)
            continue;
        for (int j = 0; j < out.size(); ++j) {
            if (i == j || out[j].state == PluginState::Rejected)
                continue;
            QString clash;
            if (out[i].meta.id == out[j].meta.id)
                clash = QStringLiteral("Plugin id \"%1\"").arg(out[i].meta.id);
            for (const ScreenMeta& a : std::as_const(out[i].meta.screens)) {
                for (const ScreenMeta& b : std::as_const(out[j].meta.screens)) {
                    if (clash.isEmpty() && a.id == b.id)
                        clash = QStringLiteral("Screen id \"%1\"").arg(a.id);
                }
            }
            if (!clash.isEmpty() && !(trusted(out[i]) && !trusted(out[j])))
                refused.insert(i, QStringLiteral("%1 is also used by %2.").arg(clash, out[j].file_name));
        }
    }
    for (auto it = refused.constBegin(); it != refused.constEnd(); ++it) {
        out[it.key()].state = PluginState::Rejected;
        out[it.key()].error = it.value();
    }
    return out;
}

void PluginManager::collect_crashes() {
    const QDir markers(QFileInfo(marker_path(QStringLiteral("x"))).absolutePath());
    const QStringList left = markers.entryList({QStringLiteral("*.lock")}, QDir::Files);
    if (left.isEmpty())
        return;
    const ApprovalRecord record = read_approvals();
    if (!record.readable)
        return; // the markers stay until the record can be read
    Approvals approvals = record.approvals;
    for (const QString& lock_name : left) {
        QLockFile lock(markers.absoluteFilePath(lock_name));
        lock.setStaleLockTime(0); // only a dead owner makes it stale
        if (!lock.tryLock(0))
            continue; // another running terminal is loading it right now
        const QString file_name = lock_name.chopped(5);
        if (approvals.approved.contains(file_name)) {
            approvals.crashed.insert(file_name, approvals.approved.value(file_name));
            LOG_ERROR(kPluginTag, QStringLiteral("The terminal stopped while loading %1: skipping it").arg(file_name));
        }
        lock.unlock(); // removes the marker
    }
    QString error;
    if (!write_approvals(approvals, &error)) {
        record_write_error_ = error;
        LOG_ERROR(kPluginTag, QStringLiteral("Cannot write the plugin record: %1").arg(error));
    }
}

void PluginManager::load(PluginEntry& entry) {
    const auto fail = [&entry](PluginState state, const QString& why) {
        entry.state = state;
        entry.error = why;
        LOG_WARN(kPluginTag, QStringLiteral("Not loaded: %1 — %2").arg(entry.file_name, why));
    };
    QDir().mkpath(QFileInfo(marker_path(entry.file_name)).absolutePath());
    QLockFile marker(marker_path(entry.file_name));
    marker.setStaleLockTime(0);
    marker.tryLock(0); // released on every return; left behind only by a crash

    // Checked again here, right before the library is mapped: the scan is older.
    QString why;
    if (!is_safe_plugin_file(entry.path, config_.plugin_dir, &why))
        return fail(PluginState::Rejected, why);
    const ApprovalRecord record = read_approvals();
    if (!record.readable)
        return fail(PluginState::Unknown, record.error);
    if (file_sha256(entry.path) != record.approvals.approved.value(entry.file_name))
        return fail(PluginState::Changed, QStringLiteral("The file changed; enable it again to load it."));

    try {
        QPluginLoader loader(entry.path);
        QObject* root = loader.instance();
        if (!root)
            return fail(PluginState::Failed, loader.errorString());
        auto* instance = qobject_cast<plugin::IFinceptPlugin*>(root);
        if (!instance)
            return fail(PluginState::Failed, QStringLiteral("It does not implement the plugin interface."));
        std::unique_ptr<OwnedHostServices> host = config_.make_host(entry.meta.id);
        QString error;
        const bool ok = instance->initialize(host.get(), &error);
        hosts_ << host.release(); // the plugin may keep the pointer even when it declines
        if (!ok)
            return fail(PluginState::Failed, error.isEmpty() ? QStringLiteral("The plugin declined to start.") : error);
        entry.state = PluginState::Loaded;
        loaded_ << Loaded{entry, instance};
        LOG_INFO(kPluginTag, QStringLiteral("Loaded %1 %2 (%3)").arg(entry.meta.id, entry.meta.version, entry.file_name));
    } catch (const std::exception& e) {
        fail(PluginState::Failed, QString::fromUtf8(e.what()));
    } catch (...) {
        fail(PluginState::Failed, QStringLiteral("The plugin threw while starting."));
    }
}

void PluginManager::load_enabled(bool load_nothing) {
    if (!load_nothing)
        collect_crashes();
    started_ = scan();
    if (load_nothing)
        return;
    for (PluginEntry& e : started_) {
        if (!record_write_error_.isEmpty() && e.state == PluginState::Enabled)
            e.state = PluginState::Unknown;
        if (e.state == PluginState::Enabled)
            load(e);
    }
}

QList<PluginEntry> PluginManager::current() const {
    QList<PluginEntry> out = scan();
    for (PluginEntry& now : out) {
        for (const PluginEntry& then : started_) {
            if (then.file_name != now.file_name || then.sha256 != now.sha256 || now.state != PluginState::Enabled)
                continue;
            if (then.state == PluginState::Loaded || then.state == PluginState::Failed) {
                now.state = then.state;
                now.error = then.error;
            }
        }
    }
    return out;
}

QString PluginManager::record_error() const {
    const ApprovalRecord record = read_approvals();
    return record.readable ? record_write_error_ : record.error;
}

bool PluginManager::enable(const PluginEntry& entry, QString* error) {
    if (entry.state == PluginState::Rejected || entry.sha256.isEmpty()) {
        if (error)
            *error = entry.error;
        return false;
    }
    ApprovalRecord record = read_approvals();
    if (!record.readable) {
        if (error)
            *error = record.error;
        return false;
    }
    record.approvals.approved.insert(entry.file_name, entry.sha256);
    record.approvals.crashed.remove(entry.file_name);
    return write_approvals(record.approvals, error);
}

bool PluginManager::disable(const QString& file_name, QString* error) {
    ApprovalRecord record = read_approvals();
    if (!record.readable) {
        if (error)
            *error = record.error;
        return false;
    }
    record.approvals.approved.remove(file_name);
    record.approvals.crashed.remove(file_name);
    return write_approvals(record.approvals, error);
}

QList<ScreenMeta> PluginManager::loaded_screens() const {
    QList<ScreenMeta> out;
    for (const Loaded& l : loaded_)
        out += l.entry.meta.screens;
    return out;
}

QList<HeldScreen> PluginManager::held_screens() const {
    QList<HeldScreen> out;
    for (const PluginEntry& e : started_) {
        const bool held = e.state == PluginState::Enabled || e.state == PluginState::Changed ||
                          e.state == PluginState::Crashed || e.state == PluginState::Failed;
        // Unreadable record: which files were approved is not known, so keep every panel.
        const bool unknown = e.state == PluginState::Unknown;
        if (!unknown && (!e.approved || !held))
            continue;
        for (const ScreenMeta& s : e.meta.screens)
            out << HeldScreen{s, e.state, e.error};
    }
    return out;
}

QWidget* PluginManager::create_screen(const QString& screen_id, QWidget* parent, QString* error) {
    const auto fail = [error](const QString& why) -> QWidget* {
        if (error)
            *error = why;
        LOG_ERROR(kPluginTag, why);
        return nullptr;
    };
    for (const Loaded& l : std::as_const(loaded_)) {
        for (const ScreenMeta& s : l.entry.meta.screens) {
            if (s.id != screen_id)
                continue;
            QLockFile marker(marker_path(l.entry.file_name));
            marker.setStaleLockTime(0);
            marker.tryLock(0);
            try {
                QWidget* w = l.instance->create_screen(screen_id, parent);
                return w ? w : fail(QStringLiteral("%1 built no screen for \"%2\".").arg(l.entry.meta.name, screen_id));
            } catch (...) {
                return fail(QStringLiteral("%1 failed to build \"%2\".").arg(l.entry.meta.name, screen_id));
            }
        }
    }
    return fail(QStringLiteral("No loaded plugin has the screen \"%1\".").arg(screen_id));
}

} // namespace fincept::plugins
