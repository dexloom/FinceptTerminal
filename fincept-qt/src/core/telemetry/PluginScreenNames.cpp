#include "core/telemetry/PluginScreenNames.h"

#include <QMutex>
#include <QMutexLocker>
#include <QSet>

namespace fincept::telemetry {

namespace {

struct PsnBook {
    QMutex mutex;
    QSet<QString> ids;
};

PsnBook& psn_book() {
    static auto* book = new PsnBook; // never destroyed: stalls are noted from another thread
    return *book;
}

} // namespace

void mark_plugin_screen(const QString& screen_id) {
    PsnBook& book = psn_book();
    QMutexLocker lock(&book.mutex);
    book.ids.insert(screen_id);
}

QString reportable_screen_id(const QString& screen_id) {
    const QString base = screen_id.section(QLatin1Char('#'), 0, 0);
    PsnBook& book = psn_book();
    QMutexLocker lock(&book.mutex);
    return book.ids.contains(base) ? QString::fromLatin1(kPluginScreenKey) : base;
}

QString reportable_stall_where(const QString& context) {
    if (context.startsWith(QLatin1String("screen=")))
        return reportable_screen_id(context.mid(7));
    return context;
}

} // namespace fincept::telemetry
