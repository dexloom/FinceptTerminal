#pragma once
// PluginMetadata — a plugin's embedded JSON, parsed and validated. Pure (Qt
// Core): nothing here loads or runs a library.

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace fincept::plugins {

struct ScreenMeta {
    QString id;
    QString title;
    QString menu_group;
    QString description;
    QStringList aliases;
    QStringList keywords;
    bool multi_instance = false;
};

struct PluginMetadata {
    QString id;
    QString name;
    QString version;
    QList<ScreenMeta> screens;
};

/// `root` is QPluginLoader::metaData(). False with a user-facing `*error`; `out`
/// then holds whatever could be read (for listing the file).
bool parse_metadata(const QJsonObject& root, PluginMetadata* out, QString* error);

/// ^[a-z][a-z0-9_]{1,39}$ — no separator of a settings key, secret key or dock id.
bool is_valid_plugin_identifier(const QString& id);

} // namespace fincept::plugins
