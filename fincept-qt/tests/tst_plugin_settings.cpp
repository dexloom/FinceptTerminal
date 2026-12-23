// Settings > Plugins: the approval control is closed to agents, Enable asks
// first (default No), and only a Yes records the approval. Loads nothing.

#include "plugins/HostServicesImpl.h"
#include "plugins/PluginHost.h"
#include "plugins/PluginStore.h"
#include "plugins/FileSecretStore.h"
#include "screens/settings/PluginsSection.h"

#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace fincept;
using namespace fincept::plugins;

namespace {
PluginManager* g_manager = nullptr;

QPushButton* button_of(QWidget& w, const QString& text) {
    for (auto* b : w.findChildren<QPushButton*>()) {
        if (b->text() == text && !b->isHidden())
            return b;
    }
    return nullptr;
}
} // namespace

// The section asks PluginHost for these two; the rest of PluginHost is the app.
namespace fincept::plugins {
PluginManager* manager() {
    return g_manager;
}
bool disabled_for_this_run() {
    return false;
}
} // namespace fincept::plugins

class TestPluginSettings : public QObject {
    Q_OBJECT

    /// Answers the next confirmation; records how it was set up.
    void answer(QMessageBox::StandardButton with) {
        QTimer::singleShot(0, this, [this, with]() {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            QVERIFY(box);
            box_hidden_ = box->property("fincept_agent_hidden").toBool();
            default_is_no_ = box->defaultButton() == box->button(QMessageBox::No);
            box->button(with)->click();
        });
    }
    bool box_hidden_ = false;
    bool default_is_no_ = false;

  private slots:
    void enable_is_confirmed_and_closed_to_agents() {
        QTemporaryDir root;
        QVERIFY(QDir(root.path()).mkdir("plugins"));
        const QString name = QFileInfo(TST_HELLO_PLUGIN).fileName();
        QVERIFY(QFile::copy(TST_HELLO_PLUGIN, root.path() + "/plugins/" + name));
        PluginManager::Config config;
        config.plugin_dir = root.path() + "/plugins";
        config.state_dir = root.path();
        FileSecretStore::use(root.path() + "/secure-store");
        PluginManager manager(config);
        g_manager = &manager;

        screens::PluginsSection section;
        QVERIFY(section.property("fincept_agent_hidden").toBool());
        section.show();

        QPushButton* enable = button_of(section, "Enable");
        QVERIFY(enable);
        answer(QMessageBox::No);
        enable->click();
        QVERIFY(box_hidden_);
        QVERIFY(default_is_no_);
        QVERIFY(read_approvals().approvals.approved.isEmpty());

        answer(QMessageBox::Yes);
        button_of(section, "Enable")->click();
        QCOMPARE(read_approvals().approvals.approved.value(name), file_sha256(TST_HELLO_PLUGIN));

        QPushButton* disable = button_of(section, "Disable");
        QVERIFY(disable);
        disable->click();
        QVERIFY(read_approvals().approvals.approved.isEmpty());

        // Unreadable: the section says so and offers nothing to press.
        FileSecretStore::failing = true;
        section.hide();
        section.show();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // the old cards
        QCoreApplication::processEvents();                                   // shows the new ones
        QVERIFY(!button_of(section, "Enable") && !button_of(section, "Disable"));
        bool said = false;
        for (auto* label : section.findChildren<QLabel*>())
            said = said || (!label->isHidden() && label->text().contains("could not be used"));
        QVERIFY(said);
        FileSecretStore::failing = false;
        g_manager = nullptr;
    }
};

QTEST_MAIN(TestPluginSettings)
#include "tst_plugin_settings.moc"
