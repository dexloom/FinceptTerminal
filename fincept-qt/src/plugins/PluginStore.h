#pragma once
// PluginStore — what the user approved, and which plugin files may be touched.
//
// The record is one value in SecureStorage, under a key of the terminal's own
// (outside the "plugin:<id>:" namespace plugins get):
//   { "approved": { "<file name>": "<sha256>" },   the user enabled these bytes
//     "crashed":  { "<file name>": "<sha256>" } }  the terminal died loading them
// SecureStorage is AES-GCM authenticated, so a tool that can only write files
// (a workflow node, a save dialog, a script's output path) cannot make a valid
// record, and no tool stores a value under a key of its choosing.
//
// The limit: the storage key is protected by the user account only. Another
// process of the same user can derive it (macOS/Linux) or unwrap it (Windows,
// DPAPI), so this stops file writes, not targeted malware — including code an
// agent is allowed to run. Whoever can overwrite the database file can also
// bring back an older record.

#include <QHash>
#include <QString>

namespace fincept::plugins {

struct Approvals {
    QHash<QString, QString> approved; ///< file name → sha256 hex
    QHash<QString, QString> crashed;  ///< file name → sha256 hex
};

inline constexpr const char* kApprovalsKey = "host/plugin_approvals";

struct ApprovalRecord {
    Approvals approvals;
    /// False when the record could not be read. That is not "nothing approved":
    /// nothing is loaded, and nothing is written over it.
    bool readable = true;
    QString error; ///< why not, in words
};

/// Empty and readable when nothing has been stored yet.
ApprovalRecord read_approvals();
bool write_approvals(const Approvals& approvals, QString* error);

/// SHA-256 of the file, hex; empty when it cannot be read whole.
QString file_sha256(const QString& path);

/// A regular file directly inside `dir`; neither it nor `dir` is a symlink.
bool is_safe_plugin_file(const QString& path, const QString& dir, QString* error);

} // namespace fincept::plugins
