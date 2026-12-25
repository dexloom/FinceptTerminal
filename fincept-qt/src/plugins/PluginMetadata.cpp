#include "plugins/PluginMetadata.h"

#include "plugin_api/PluginApi.h"

#include <QJsonArray>
#include <QRegularExpression>

namespace fincept::plugins {

namespace {

constexpr int kPluginMetaMaxText = 200;
constexpr int kPluginMetaMaxList = 32;

/// '<' is dropped: these reach menus and tab titles, which would render markup.
QString plugin_meta_text(const QJsonObject& o, const char* key) {
    return o.value(QLatin1String(key)).toString().remove(QLatin1Char('<')).simplified().left(kPluginMetaMaxText);
}

QStringList plugin_meta_words(const QJsonObject& o, const char* key) {
    QStringList out;
    const QJsonArray array = o.value(QLatin1String(key)).toArray();
    for (const QJsonValue& v : array) {
        const QString word = v.toString().simplified().left(kPluginMetaMaxText);
        if (!word.isEmpty() && out.size() < kPluginMetaMaxList)
            out << word;
    }
    return out;
}

} // namespace

bool is_valid_plugin_identifier(const QString& id) {
    static const QRegularExpression rx(QStringLiteral("\\A[a-z][a-z0-9_]{1,39}\\z"));
    return rx.match(id).hasMatch();
}

bool parse_metadata(const QJsonObject& root, PluginMetadata* out, QString* error) {
    *out = {};
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return false;
    };

    const QString iid = root.value(QLatin1String("IID")).toString();
    if (iid.isEmpty())
        return fail(QStringLiteral("Not a Qt plugin."));
    const QJsonObject meta = root.value(QLatin1String("MetaData")).toObject();
    out->id = meta.value(QLatin1String("id")).toString();
    out->name = plugin_meta_text(meta, "name");
    out->version = plugin_meta_text(meta, "version");

    const QString prefix = QStringLiteral("in.fincept.terminal.Plugin/");
    if (!iid.startsWith(prefix))
        return fail(QStringLiteral("Not a Fincept Terminal plugin."));
    const int declared = meta.value(QLatin1String("api_version")).toInt(-1);
    if (iid != QLatin1String(FINCEPT_PLUGIN_IID) || declared != plugin::kApiVersion) {
        return fail(QStringLiteral("Built for plugin API %1; this terminal supports API %2.")
                        .arg(iid == QLatin1String(FINCEPT_PLUGIN_IID)
                                 ? (declared < 0 ? QStringLiteral("(not stated)") : QString::number(declared))
                                 : iid.mid(prefix.size()).left(16))
                        .arg(plugin::kApiVersion));
    }
    if (!is_valid_plugin_identifier(out->id))
        return fail(QStringLiteral("Invalid plugin id \"%1\" (a-z, 0-9 and _, starting with a letter).").arg(out->id));
    if (out->name.isEmpty() || out->version.isEmpty())
        return fail(QStringLiteral("The metadata has no name or no version."));

    const QJsonArray screens = meta.value(QLatin1String("screens")).toArray();
    if (screens.isEmpty() || screens.size() > kPluginMetaMaxList)
        return fail(QStringLiteral("The metadata must list between 1 and %1 screens.").arg(kPluginMetaMaxList));
    QStringList seen;
    for (const QJsonValue& v : screens) {
        const QJsonObject o = v.toObject();
        ScreenMeta s;
        s.id = o.value(QLatin1String("id")).toString(); // ids exactly as written
        s.title = plugin_meta_text(o, "title");
        s.menu_group = plugin_meta_text(o, "menu_group");
        s.description = plugin_meta_text(o, "description");
        s.aliases = plugin_meta_words(o, "aliases");
        s.keywords = plugin_meta_words(o, "keywords");
        s.multi_instance = o.value(QLatin1String("multi_instance")).toBool();
        if (!is_valid_plugin_identifier(s.id))
            return fail(QStringLiteral("Invalid screen id \"%1\".").arg(s.id));
        if (s.title.isEmpty())
            return fail(QStringLiteral("Screen \"%1\" has no title.").arg(s.id));
        if (seen.contains(s.id))
            return fail(QStringLiteral("Screen id \"%1\" is listed twice.").arg(s.id));
        if (s.menu_group.isEmpty())
            s.menu_group = QStringLiteral("Plugins");
        seen << s.id;
        out->screens << s;
    }
    return true;
}

} // namespace fincept::plugins
