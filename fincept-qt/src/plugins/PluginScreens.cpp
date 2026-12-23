#include "plugins/PluginScreens.h"

#include "core/logging/Logger.h"
#include "screens/common/IStatefulScreen.h"

#include <QCoreApplication>
#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

namespace fincept::plugins {

namespace {

/// What the router gets for a plugin screen: a built-in kind of stateful screen
/// around the plugin's widget.
class PluginScreenWidget final : public QWidget, public screens::IStatefulScreen {
  public:
    PluginScreenWidget(PluginManager& manager, const QString& screen_id, QWidget* parent)
        : QWidget(parent), id_(screen_id) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        QString error;
        content_ = manager.create_screen(screen_id, this, &error);
        if (!content_) {
            auto* label = new QLabel(error, this);
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            label->setAlignment(Qt::AlignCenter);
            content_ = label;
        }
        layout->addWidget(content_);
    }
    void restore_state(const QVariantMap& state) override {
        if (auto* s = qobject_cast<plugin::IPluginScreen*>(content_.data()))
            s->restore_state(state);
    }
    QVariantMap save_state() const override {
        auto* s = qobject_cast<plugin::IPluginScreen*>(content_.data());
        return s ? s->save_state() : QVariantMap{};
    }
    QString state_key() const override { return id_; }
    int state_version() const override {
        auto* s = qobject_cast<plugin::IPluginScreen*>(content_.data());
        return s ? s->state_version() : 1;
    }

  private:
    QString id_;
    QPointer<QWidget> content_;
};

QString plugin_held_reason(const HeldScreen& h) {
    const auto text = [](const char* s) { return QCoreApplication::translate("fincept::plugins", s); };
    switch (h.state) {
        case PluginState::Enabled:
            return text("The terminal was started without plugins.");
        case PluginState::Changed:
            return text("The plugin file has changed since you enabled it, so it has not been loaded.");
        case PluginState::Unknown:
            return text("The list of enabled plugins could not be read, so no plugin has been loaded.");
        case PluginState::Crashed:
            return text("The terminal stopped while loading this plugin, so it has been skipped.");
        default:
            break;
    }
    return text("The plugin could not be loaded.") + QLatin1Char(' ') + h.error;
}

/// Not an IStatefulScreen, on purpose: the saved state of the panel stays as the
/// plugin last wrote it.
QWidget* make_placeholder(const HeldScreen& held, QWidget* parent) {
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    layout->addStretch();
    const auto line = [page, layout](const QString& name, const QString& text) {
        auto* label = new QLabel(page);
        label->setObjectName(name);
        label->setTextFormat(Qt::PlainText); // metadata and loader errors are not markup
        label->setText(text);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignCenter);
        layout->addWidget(label);
    };
    line(QStringLiteral("pluginPlaceholderTitle"),
         QCoreApplication::translate("fincept::plugins", "%1 is not loaded").arg(held.screen.title));
    line(QStringLiteral("pluginPlaceholderReason"), plugin_held_reason(held));
    line(QStringLiteral("pluginPlaceholderAction"),
         QCoreApplication::translate("fincept::plugins",
                                     "Go to Settings > Plugins. A change there applies after a restart."));
    layout->addStretch();
    return page;
}

} // namespace

void register_plugin_screens(PluginManager& manager, const QStringList& taken, const RegisterScreen& add) {
    QStringList used = taken;
    for (const ScreenMeta& s : manager.loaded_screens()) {
        if (used.contains(s.id)) {
            LOG_WARN("Plugins", QStringLiteral("Screen id already registered, plugin screen skipped: %1").arg(s.id));
            continue;
        }
        used << s.id;
        add(s.id, [&manager, id = s.id](QWidget* parent) -> QWidget* {
            return new PluginScreenWidget(manager, id, parent);
        });
    }
    for (const HeldScreen& h : manager.held_screens()) {
        if (used.contains(h.screen.id))
            continue;
        used << h.screen.id;
        add(h.screen.id, [h](QWidget* parent) { return make_placeholder(h, parent); });
    }
}

QWidget* plugin_screen_containing(QWidget* w) {
    for (; w; w = w->parentWidget()) {
        if (dynamic_cast<PluginScreenWidget*>(w))
            return w;
    }
    return nullptr;
}

} // namespace fincept::plugins
