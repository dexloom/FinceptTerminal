// PluginsSection.cpp — see PluginsSection.h.
#include "screens/settings/PluginsSection.h"

#include "plugins/PluginHost.h"
#include "screens/settings/SettingsStyles.h"

#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace fincept::screens {

namespace {

constexpr const char* kPluginsAgentHidden = "fincept_agent_hidden"; // mcp/core/UiModel.cpp

/// Names, versions and errors come from the plugin file: never rich text.
QLabel* plugins_section_label(const QString& text, const QString& style) {
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setStyleSheet(style);
    return label;
}

QString plugins_section_status(const plugins::PluginEntry& e) {
    using plugins::PluginState;
    switch (e.state) {
        case PluginState::Rejected:
            return PluginsSection::tr("Refused: %1").arg(e.error);
        case PluginState::NeedsApproval:
            return PluginsSection::tr("Not enabled");
        case PluginState::Changed:
            return PluginsSection::tr("The file changed since you enabled it. Not loaded until you enable it again.");
        case PluginState::Crashed:
            return PluginsSection::tr("The terminal stopped while loading it. Skipped until you enable it again.");
        case PluginState::Enabled:
            return plugins::disabled_for_this_run()
                       ? PluginsSection::tr("Enabled. Not loaded: the terminal was started without plugins.")
                       : PluginsSection::tr("Enabled. Loads at the next start.");
        case PluginState::Loaded:
            return PluginsSection::tr("Loaded");
        case PluginState::Failed:
            return PluginsSection::tr("Failed to load: %1").arg(e.error);
        case PluginState::Unknown:
            return PluginsSection::tr("Not loaded: the list of enabled plugins cannot be read.");
    }
    return {};
}

} // namespace

PluginsSection::PluginsSection(QWidget* parent) : QWidget(parent) {
    using namespace settings_styles;
    setProperty(kPluginsAgentHidden, true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget;
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(20, 20, 20, 20);
    vl->setSpacing(10);

    vl->addWidget(plugins_section_label(tr("PLUGINS"), section_title_ss()));
    vl->addWidget(plugins_section_label(
        tr("A plugin runs inside the terminal with all of its rights: it can read your broker credentials and keys, "
           "and place orders. Enable only files from someone you trust. Changes take effect the next time the "
           "terminal starts."),
        QString("color:%1;font-weight:700;background:transparent;").arg(ui::colors::WARNING())));
    const auto* manager = plugins::manager();
    vl->addWidget(plugins_section_label(
        tr("Plugins folder: %1").arg(manager ? QDir::toNativeSeparators(manager->plugin_dir()) : QString()),
        label_ss()));
    notice_ = plugins_section_label(QString(), label_ss());
    notice_->hide();
    vl->addWidget(notice_);
    list_ = new QVBoxLayout;
    list_->setSpacing(10);
    vl->addLayout(list_);
    vl->addStretch();

    scroll->setWidget(page);
    root->addWidget(scroll);
}

void PluginsSection::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    reload();
}

void PluginsSection::reload() {
    using namespace settings_styles;
    while (QLayoutItem* item = list_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    auto* manager = plugins::manager();
    const auto entries = manager ? manager->current() : QList<plugins::PluginEntry>{};
    const QString record_error = manager ? manager->record_error() : QString();
    if (!record_error.isEmpty()) {
        list_->addWidget(plugins_section_label(
            tr("The list of enabled plugins could not be used: %1. No plugin is enabled or disabled until it can; "
               "nothing is overwritten.")
                .arg(record_error),
            QString("color:%1;font-weight:700;background:transparent;").arg(ui::colors::WARNING())));
    }
    if (entries.isEmpty()) {
        list_->addWidget(plugins_section_label(tr("No plugin files found."), label_ss()));
        return;
    }
    for (const plugins::PluginEntry& e : entries) {
        auto* card = new QFrame;
        card->setObjectName(QStringLiteral("pluginCard")); // the theme draws no frame of its own
        card->setStyleSheet(QString("QFrame#pluginCard{border:1px solid %1;}").arg(ui::colors::BORDER_MED()));
        auto* row = new QHBoxLayout(card);
        auto* text = new QVBoxLayout;
        const QString name = e.meta.name.isEmpty() ? e.file_name : e.meta.name;
        const QString detail = e.meta.id.isEmpty() ? name : tr("%1  %2  (id: %3)").arg(name, e.meta.version, e.meta.id);
        text->addWidget(plugins_section_label(detail, sub_title_ss()));
        text->addWidget(plugins_section_label(QDir::toNativeSeparators(e.path), label_ss()));
        text->addWidget(plugins_section_label(plugins_section_status(e), label_ss()));
        row->addLayout(text, 1);

        using plugins::PluginState;
        const bool on = e.state == PluginState::Enabled || e.state == PluginState::Loaded ||
                        e.state == PluginState::Failed;
        // A refused file still on record (two files with one id) can be disabled.
        if (record_error.isEmpty() && (e.state != PluginState::Rejected || e.approved)) {
            const bool offer_disable = on || e.state == PluginState::Rejected;
            auto* button = new QPushButton(offer_disable ? tr("Disable") : tr("Enable"));
            button->setStyleSheet(btn_secondary_ss());
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, this, [this, e, offer_disable]() { toggle(e, !offer_disable); });
            row->addWidget(button, 0, Qt::AlignTop);
        }
        list_->addWidget(card);
    }
}

void PluginsSection::toggle(const plugins::PluginEntry& entry, bool enable) {
    auto* manager = plugins::manager();
    if (!manager)
        return;
    if (enable) {
        QMessageBox box(QMessageBox::Warning, tr("Enable plugin"),
                        tr("Enable \"%1\" %2 (id: %5)?\n\n%3\nSHA-256 %4\n\nIt will run with all of the terminal's rights, "
                           "including access to your credentials.")
                            .arg(entry.meta.name, entry.meta.version, QDir::toNativeSeparators(entry.path),
                                 entry.sha256, entry.meta.id),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.setTextFormat(Qt::PlainText);
        box.setDefaultButton(QMessageBox::No);
        box.setProperty(kPluginsAgentHidden, true);
        if (box.exec() != QMessageBox::Yes)
            return;
    }
    QString error;
    const bool ok = enable ? manager->enable(entry, &error) : manager->disable(entry.file_name, &error);
    notice_->setText(ok ? tr("Saved. Restart the terminal to apply.") : tr("Could not save: %1").arg(error));
    notice_->show();
    reload();
}

} // namespace fincept::screens
