#include "plugins/PluginStore.h"

#include "storage/secure/SecureStorage.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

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

ApprovalRecord read_approvals() {
    ApprovalRecord out;
    const SecretRead stored = SecureStorage::instance().read(QString::fromLatin1(kApprovalsKey));
    if (stored.is_not_found())
        return out;
    const QJsonDocument doc = stored.found() ? QJsonDocument::fromJson(stored.value.toUtf8()) : QJsonDocument();
    if (!doc.isObject()) {
        out.readable = false;
        out.error = stored.found() ? QStringLiteral("the stored record is damaged") : stored.reason();
        return out;
    }
    out.approvals.approved = plugin_store_map(doc.object().value(QLatin1String("approved")).toObject());
    out.approvals.crashed = plugin_store_map(doc.object().value(QLatin1String("crashed")).toObject());
    return out;
}

bool write_approvals(const Approvals& approvals, QString* error) {
    const QJsonObject root{{QStringLiteral("approved"), plugin_store_json(approvals.approved)},
                           {QStringLiteral("crashed"), plugin_store_json(approvals.crashed)}};
    const auto written = SecureStorage::instance().store_verified(
        QString::fromLatin1(kApprovalsKey), QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
    if (written.is_err() && error)
        *error = QString::fromStdString(written.error());
    return written.is_ok();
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
