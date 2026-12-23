#pragma once
// PluginStore — what the user approved, and which plugin files may be touched.
//
// The record is a file of its own, <data root>/plugin-approvals.json, not a row
// in the settings table: no settings writer, cloud sync or MCP tool goes near it.
//   { "approved": { "<file name>": "<sha256>" },   the user enabled these bytes
//     "crashed":  { "<file name>": "<sha256>" } }  the terminal died loading them
// Qt Core only.

#include <QHash>
#include <QString>

namespace fincept::plugins {

struct Approvals {
    QHash<QString, QString> approved; ///< file name → sha256 hex
    QHash<QString, QString> crashed;  ///< file name → sha256 hex
};

/// Nothing approved when the file is missing or unreadable.
Approvals read_approvals(const QString& path);
bool write_approvals(const QString& path, const Approvals& approvals, QString* error);

/// SHA-256 of the file, hex; empty when it cannot be read whole.
QString file_sha256(const QString& path);

/// A regular file directly inside `dir`; neither it nor `dir` is a symlink.
bool is_safe_plugin_file(const QString& path, const QString& dir, QString* error);

} // namespace fincept::plugins
