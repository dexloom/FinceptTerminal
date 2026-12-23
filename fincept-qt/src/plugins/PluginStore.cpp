#include "plugins/PluginStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace fincept::plugins {

namespace {

QHash<QString, QString> plugin_store_map(const QJsonObject& o) {
    QHash<QString, QString> out;
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
        const QString sha = it.value().toString();
        if (!sha.isEmpty())
            out.insert(it.key(), sha);
    }
    return out;
}

QJsonObject plugin_store_json(const QHash<QString, QString>& map) {
    QJsonObject o;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        o.insert(it.key(), it.value());
    return o;
}

} // namespace

Approvals read_approvals(const QString& path) {
    Approvals out;
    QFile f(path);
    if (QFileInfo(path).isSymLink() || !f.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    out.approved = plugin_store_map(root.value(QLatin1String("approved")).toObject());
    out.crashed = plugin_store_map(root.value(QLatin1String("crashed")).toObject());
    return out;
}

bool write_approvals(const QString& path, const Approvals& approvals, QString* error) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    const QJsonObject root{{QStringLiteral("approved"), plugin_store_json(approvals.approved)},
                           {QStringLiteral("crashed"), plugin_store_json(approvals.crashed)}};
    const QByteArray data = QJsonDocument(root).toJson();
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QString file_sha256(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f))
        return {};
    return QString::fromLatin1(hash.result().toHex());
}

bool is_safe_plugin_file(const QString& path, const QString& dir, QString* error) {
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return false;
    };
    const QFileInfo folder(dir);
    const QFileInfo file(path);
    if (folder.isSymLink() || !folder.isDir())
        return fail(QStringLiteral("The plugins folder is a link or is not a folder."));
    if (file.isSymLink())
        return fail(QStringLiteral("Symbolic links are not loaded: copy the file itself into the plugins folder."));
    if (!file.isFile())
        return fail(QStringLiteral("Not a regular file."));
    const QString parent = QFileInfo(file.absolutePath()).canonicalFilePath();
    if (parent.isEmpty() || parent != folder.canonicalFilePath())
        return fail(QStringLiteral("The file resolves outside the plugins folder."));
    return true;
}

} // namespace fincept::plugins
