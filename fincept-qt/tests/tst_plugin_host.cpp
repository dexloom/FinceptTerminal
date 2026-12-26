// The plugin loader: metadata rules, what is refused, approval by SHA-256, link
// refusal, crash skip, per-plugin keys, and a real load of the sample plugin
// (examples/plugins/hello) and of a test plugin that dies while loading.

#include "app/DockInstanceGuard.h"
#include "core/command/CommandSeed.h"
#include "core/identity/Uuid.h"
#include "core/session/ScreenStateManager.h"
#include "core/telemetry/PluginScreenNames.h"
#include "plugins/HostServicesImpl.h"
#include "plugins/PluginManager.h"
#include "plugins/PluginScreens.h"
#include "plugins/PluginStore.h"
#include "plugins/FileSecretStore.h"
#include "screens/common/IStatefulScreen.h"
#include "storage/cache/TabSessionStore.h"
#include "storage/sqlite/CacheDatabase.h"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QProcess>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

#include <DockManager.h>
#include <DockWidget.h>

using namespace fincept;
using namespace fincept::plugins;
using fincept::plugin::Stored;

namespace {

/// In-memory stand-ins for the terminal's settings table and secure store.
struct FakeStores {
    QHash<QString, QString> settings;
    QHash<QString, QString> secrets;
    QStringList categories;
};

class FakeTheme : public plugin::ITheme {
  public:
    QColor color(const QString&) const override { return QColor(Qt::black); }
    QColor chart_color(int) const override { return QColor(Qt::blue); }
    bool is_dark() const override { return true; }
    QFont font(int) const override { return {}; }
    QString css_px(int) const override { return QStringLiteral("12"); }
    void on_changed(const QObject*, std::function<void()> fn) override { listeners << fn; }
    QList<std::function<void()>> listeners;
};

HostBackends fake_backends(FakeStores& stores, FakeTheme& theme) {
    const auto read = [](const QHash<QString, QString>& map, const QString& key) -> Stored {
        if (!map.contains(key))
            return {Stored::Status::Missing, {}, {}};
        return {Stored::Status::Found, map.value(key), {}};
    };
    HostBackends b;
    b.theme = &theme;
    b.setting_read = [&stores, read](const QString& k) { return read(stores.settings, k); };
    b.setting_write = [&stores](const QString& k, const QString& v, const QString& category, QString*) {
        stores.settings.insert(k, v);
        stores.categories << category;
        return true;
    };
    b.setting_remove = [&stores](const QString& k, QString*) { stores.settings.remove(k);
        return true;
    };
    b.secret_read = [&stores, read](const QString& k) { return read(stores.secrets, k); };
    b.secret_write = [&stores](const QString& k, const QString& v, QString*) {
        stores.secrets.insert(k, v);
        return true;
    };
    b.secret_remove = [&stores](const QString& k, QString*) { stores.secrets.remove(k);
        return true;
    };
    return b;
}

/// Stands in for the terminal's AI model: requests end when the test says so.
struct FakeAgent {
    struct Run {
        plugin::AgentRequest request;
        std::function<void(const plugin::AgentReply&)> done;
        bool stopped = false;
    };
    QList<std::shared_ptr<Run>> runs;
    QString why_not;           ///< not empty = unavailable
    bool answer_at_once = false; ///< report the end from inside start

    void wire(HostBackends& b) {
        b.agent_available = [this](QString* why) {
            if (why)
                *why = why_not;
            return why_not.isEmpty();
        };
        b.agent_model = []() { return QStringLiteral("fake-model"); };
        b.agent_start = [this](const plugin::AgentRequest& request,
                               std::function<void(const plugin::AgentReply&)> done) {
            auto run = std::make_shared<Run>(Run{request, std::move(done)});
            runs << run;
            if (answer_at_once)
                answer(runs.size() - 1, QStringLiteral("at once"));
            return std::function<void()>([run]() {
                run->stopped = true;
                plugin::AgentReply reply; // the terminal reports a stopped run right away
                reply.error = QStringLiteral("stopped by the backend");
                run->done(reply);
            });
        };
    }
    void answer(int index, const QString& text) {
        plugin::AgentReply reply;
        reply.ok = true;
        reply.text = text;
        runs.at(index)->done(reply);
    }
};

plugin::IAgent* agent_of(OwnedHostServices& host) {
    return static_cast<plugin::IAgent*>(host.query_service(FINCEPT_PLUGIN_AGENT_IID));
}

/// A throwaway data folder with a plugins folder in it.
struct Sandbox {
    QTemporaryDir root;
    FakeStores stores;
    FakeTheme theme;
    QStringList reserved;
    std::function<void()> during_scan;

    Sandbox() {
        QDir(root.path()).mkdir("plugins");
        FileSecretStore::use(root.path() + "/secure-store");
    }
    QString dir() const { return root.path() + "/plugins"; }
    QString path(const QString& name) const { return dir() + '/' + name; }
    QString add(const QString& source, const QString& name) {
        if (!QFile::copy(source, path(name)))
            qFatal("cannot copy %s", qUtf8Printable(source));
        QFile::setPermissions(path(name), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        return path(name);
    }
    PluginManager::Config config() {
        PluginManager::Config c;
        c.plugin_dir = dir();
        c.state_dir = root.path();
        c.screen_reserved = [this](const QString& id) {
            if (during_scan)
                during_scan();
            return reserved.contains(id);
        };
        c.make_host = [this](const QString& id) { return make_host_services(id, fake_backends(stores, theme)); };
        return c;
    }
};

QString hello_name() {
    return QFileInfo(TST_HELLO_PLUGIN).fileName();
}
QString crashing_name() {
    return QFileInfo(TST_CRASHING_PLUGIN).fileName();
}

PluginEntry entry_of(const QList<PluginEntry>& entries, const QString& file_name) {
    for (const PluginEntry& e : entries) {
        if (e.file_name == file_name)
            return e;
    }
    return {};
}

void append_byte(const QString& path) {
    QFile f(path);
    if (f.open(QIODevice::Append))
        f.write("x", 1);
}

QJsonObject metadata(const QString& iid, const QJsonObject& meta) {
    return {{"IID", iid}, {"MetaData", meta}};
}

/// One start of the terminal, as far as plugin panels go: a manager, the
/// factories the router would get, a dock manager, and the router's two rules —
/// only a panel with a factory is prepared before a layout restore, and only an
/// IStatefulScreen is restored and saved.
struct Run {
    PluginManager manager;
    QHash<QString, std::function<QWidget*(QWidget*)>> factories;
    QWidget window;
    ads::CDockManager dock{&window};
    PanelInstanceId uuid = PanelInstanceId::from_name(QStringLiteral("w0:hello"));
    QWidget* screen = nullptr;

    explicit Run(Sandbox& box, bool without_plugins = false) : manager(box.config()) {
        manager.load_enabled(without_plugins);
        register_plugin_screens(manager, {"dashboard"}, [this](const QString& id, auto f) { factories[id] = f; });
    }
    ads::CDockWidget* panel(const QString& id) {
        auto* w = new ads::CDockWidget(&dock, id);
        w->setObjectName(id);
        w->setWidget(new QWidget);
        return w;
    }
    void prepare() {
        dock.addDockWidget(ads::LeftDockWidgetArea, panel("dashboard"));
        if (factories.contains("hello"))
            dock.addDockWidget(ads::RightDockWidgetArea, panel("hello"));
    }
    screens::IStatefulScreen* open_hello() {
        screen = factories.value("hello")(&window);
        auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen);
        if (stateful)
            ScreenStateManager::instance().restore_by_uuid(stateful, uuid.to_string(), true);
        return stateful;
    }
    void quit() {
        if (auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen))
            ScreenStateManager::instance().save_now_by_uuid_sync(stateful, uuid.to_string());
    }
    QString text(const char* name) const {
        auto* label = screen ? screen->findChild<QLabel*>(name) : nullptr;
        return label ? label->text() : QString();
    }
};
QJsonObject good_meta() {
    return {{"id", "demo"},
            {"name", "Demo"},
            {"version", "1.0"},
            {"api_version", 1},
            {"screens", QJsonArray{QJsonObject{{"id", "demo_screen"}, {"title", "Demo"}}}}};
}

/// Answers each connection with `response` and records what was asked.
class OneShotServer : public QTcpServer {
  public:
    explicit OneShotServer(QByteArray response) : response_(std::move(response)) {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket* s = nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, s, [this, s]() {
                requests += s->readAll();
                if (requests.contains("\r\n\r\n")) {
                    s->write(response_);
                    s->disconnectFromHost();
                }
            });
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1/x").arg(serverPort())); }
    QByteArray requests;

  private:
    QByteArray response_;
};

const QByteArray kOk = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";

} // namespace

class TestPluginHost : public QObject {
    Q_OBJECT

  private slots:
    void metadata_is_validated() {
        PluginMetadata m;
        QString error;
        QVERIFY2(parse_metadata(metadata(FINCEPT_PLUGIN_IID, good_meta()), &m, &error), qPrintable(error));
        QCOMPARE(m.screens.size(), 1);
        QCOMPARE(m.screens.first().menu_group, QString("Plugins"));

        QVERIFY(!parse_metadata({}, &m, &error));
        QVERIFY(!parse_metadata(metadata("org.example.Other/1", good_meta()), &m, &error));
        QVERIFY(!parse_metadata(metadata("in.fincept.terminal.Plugin/2", good_meta()), &m, &error));
        QVERIFY2(error.contains("API 2") && error.contains("supports API 1"), qPrintable(error));
        QJsonObject meta = good_meta();
        meta["api_version"] = 2;
        QVERIFY(!parse_metadata(metadata(FINCEPT_PLUGIN_IID, meta), &m, &error));
        QVERIFY2(error.contains("supports API 1"), qPrintable(error));
        for (const char* bad : {"", "a", "Demo", "de.mo", "de:mo", "de#mo", "../x", "demo\n"}) {
            meta = good_meta();
            meta["id"] = bad;
            QVERIFY2(!parse_metadata(metadata(FINCEPT_PLUGIN_IID, meta), &m, &error), bad);
        }
        meta = good_meta();
        meta["screens"] = QJsonArray{};
        QVERIFY(!parse_metadata(metadata(FINCEPT_PLUGIN_IID, meta), &m, &error));
        const QJsonObject screen{{"id", "twice"}, {"title", "T"}};
        meta["screens"] = QJsonArray{screen, screen};
        QVERIFY(!parse_metadata(metadata(FINCEPT_PLUGIN_IID, meta), &m, &error));
        QVERIFY2(error.contains("twice"), qPrintable(error));
        meta = good_meta();
        meta["name"] = "<b>Bold</b>"; // menus and tab titles must not get markup
        QVERIFY(parse_metadata(metadata(FINCEPT_PLUGIN_IID, meta), &m, &error));
        QVERIFY(!m.name.contains('<'));
    }

    void a_new_plugin_is_listed_but_not_loaded() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        PluginManager manager(box.config());
        manager.load_enabled();
        const PluginEntry e = entry_of(manager.current(), hello_name());
        QCOMPARE(e.state, PluginState::NeedsApproval);
        QCOMPARE(e.meta.id, QString("hello"));
        QCOMPARE(e.meta.version, QString("1.0.0"));
        QCOMPARE(e.sha256, file_sha256(box.path(hello_name())));
        QVERIFY(manager.loaded_screens().isEmpty());
        QString error;
        QVERIFY(!manager.create_screen("hello", nullptr, &error));
    }

    void an_empty_or_absent_folder_does_nothing() {
        Sandbox box;
        QDir(box.dir()).removeRecursively();
        PluginManager manager(box.config());
        manager.load_enabled();
        QVERIFY(manager.current().isEmpty());
        QCOMPARE(QDir(box.root.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList());
    }

    void the_sample_plugin_loads_and_works_through_the_api() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        {
            PluginManager first(box.config());
            QString error;
            QVERIFY2(first.enable(entry_of(first.scan(), hello_name()), &error), qPrintable(error));
            QVERIFY(first.loaded_screens().isEmpty()); // next start, not now
        }
        PluginManager manager(box.config());
        manager.load_enabled();
        const PluginEntry e = entry_of(manager.current(), hello_name());
        QVERIFY2(e.state == PluginState::Loaded, qPrintable(e.error));
        QCOMPARE(manager.loaded_screens().size(), 1);

        QWidget parent;
        QString error;
        QWidget* screen = manager.create_screen("hello", &parent, &error);
        QVERIFY2(screen, qPrintable(error));

        screen->findChild<QLineEdit*>("helloName")->setText("Ada");
        screen->findChild<QPushButton*>("helloSave")->click();
        QCOMPARE(box.stores.settings.value("plugin.hello.name"), QString("Ada"));
        QCOMPARE(box.stores.categories.value(0), QString("plugin.hello"));

        OneShotServer server(kOk);
        screen->findChild<QLineEdit*>("helloUrl")->setText(server.url().toString());
        screen->findChild<QPushButton*>("helloGet")->click();
        auto* answer = screen->findChild<QLabel*>("helloAnswer");
        QTRY_COMPARE(answer->text(), QString("hello"));
        QVERIFY(server.requests.toLower().contains("accept: text/plain"));
        QVERIFY(!server.requests.toLower().contains("x-api-key"));

        QVERIFY(!box.theme.listeners.isEmpty());
        box.theme.listeners.first()();

        // UI state, through the interface the router's wrapper uses.
        auto* state = qobject_cast<plugin::IPluginScreen*>(screen);
        QVERIFY(state);
        const QVariantMap saved = state->save_state();
        QCOMPARE(saved.value("url").toString(), server.url().toString());
        state->restore_state({{"url", "http://example.invalid/"}});
        QCOMPARE(screen->findChild<QLineEdit*>("helloUrl")->text(), QString("http://example.invalid/"));
    }

    void a_changed_file_needs_approval_again() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        QString error;
        PluginManager manager(box.config());
        QVERIFY(manager.enable(entry_of(manager.scan(), hello_name()), &error));
        append_byte(box.path(hello_name()));
        manager.load_enabled();
        QCOMPARE(entry_of(manager.current(), hello_name()).state, PluginState::Changed);
        QVERIFY(manager.loaded_screens().isEmpty());
    }

    void approval_covers_the_bytes_that_were_shown() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        PluginManager manager(box.config());
        const PluginEntry shown = entry_of(manager.scan(), hello_name());
        append_byte(box.path(hello_name())); // swapped while the dialog is open
        QString error;
        QVERIFY(manager.enable(shown, &error));
        QCOMPARE(entry_of(manager.scan(), hello_name()).state, PluginState::Changed);
    }

    void tampering_between_scan_and_load_is_caught() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        QString error;
        {
            PluginManager manager(box.config());
            QVERIFY(manager.enable(entry_of(manager.scan(), hello_name()), &error));
        }
        // The reserved-id check runs after the scan hashed the file, before the load.
        bool done = false;
        box.during_scan = [&box, &done]() {
            if (!std::exchange(done, true))
                append_byte(box.path(hello_name()));
        };
        PluginManager manager(box.config());
        manager.load_enabled();
        QVERIFY(done);
        QVERIFY(manager.loaded_screens().isEmpty());
        QCOMPARE(entry_of(manager.current(), hello_name()).state, PluginState::Changed);
    }

    void links_are_refused() {
#ifdef Q_OS_WIN
        QSKIP("symbolic links need a privilege on Windows");
#else
        Sandbox box;
        const QString outside = box.root.path() + "/outside_" + hello_name();
        QVERIFY(QFile::copy(TST_HELLO_PLUGIN, outside));
        QVERIFY(QFile::link(outside, box.path(hello_name())));
        QVERIFY(QFile::link(box.root.path() + "/nowhere", box.path("broken_" + hello_name())));
        PluginManager manager(box.config());
        for (const PluginEntry& e : manager.scan()) {
            QCOMPARE(e.state, PluginState::Rejected);
            QVERIFY2(e.error.contains("link", Qt::CaseInsensitive), qPrintable(e.error));
            QString error;
            QVERIFY(!manager.enable(e, &error));
        }
        QCOMPARE(manager.scan().size(), 2);

        // Even with a matching approval on record.
        QString error;
        QVERIFY(write_approvals({{{hello_name(), file_sha256(outside)}}, {}}, &error));
        manager.load_enabled();
        QVERIFY(manager.loaded_screens().isEmpty());

        // The folder itself must not be a link either.
        Sandbox linked;
        QDir(linked.dir()).removeRecursively();
        QVERIFY(QDir(linked.root.path()).mkdir("real"));
        QVERIFY(QFile::copy(TST_HELLO_PLUGIN, linked.root.path() + "/real/" + hello_name()));
        QVERIFY(QFile::link(linked.root.path() + "/real", linked.dir()));
        PluginManager through_link(linked.config());
        QCOMPARE(entry_of(through_link.scan(), hello_name()).state, PluginState::Rejected);
#endif
    }

    void a_changed_plugin_keeps_its_panel_and_saved_state() {
        QTemporaryDir db;
        QVERIFY(CacheDatabase::instance().open(db.filePath("cache.db")).is_ok());
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        QString error;
        {
            PluginManager manager(box.config());
            QVERIFY(manager.enable(entry_of(manager.scan(), hello_name()), &error));
        }
        const QString url = QStringLiteral("http://example.invalid/kept");
        const auto row = [](const PanelInstanceId& uuid) {
            return TabSessionStore::instance().load_screen_state_row_by_uuid(uuid.to_string(), 1).value();
        };
        QByteArray layout;
        QString written_at;
        {
            Run run(box);
            run.prepare();
            QVERIFY(run.open_hello());
            run.screen->findChild<QLineEdit*>("helloUrl")->setText(url);
            run.quit();
            layout = run.dock.saveState();
            const auto saved = row(run.uuid);
            QVERIFY(saved.found);
            QCOMPARE(saved.state.value("url").toString(), url);
            written_at = saved.updated_at;
        }

        append_byte(box.path(hello_name())); // an update of the plugin
        {
            Run run(box);
            QCOMPARE(entry_of(run.manager.current(), hello_name()).state, PluginState::Changed);
            QVERIFY(run.manager.loaded_screens().isEmpty());
            run.prepare();
            QVERIFY(run.dock.restoreState(layout));
            QVERIFY(run.dock.findDockWidget("hello") && !run.dock.findDockWidget("hello")->isClosed());
            QVERIFY(!run.open_hello()); // the placeholder is not stateful
            QVERIFY(run.text("pluginPlaceholderReason").contains("changed"));
            QVERIFY(run.text("pluginPlaceholderAction").contains("Settings > Plugins"));
            for (auto* label : run.screen->findChildren<QLabel*>())
                QCOMPARE(label->textFormat(), Qt::PlainText);
            run.quit();
            layout = run.dock.saveState();
            QCOMPARE(row(run.uuid).state.value("url").toString(), url);
            QCOMPARE(row(run.uuid).updated_at, written_at);
            // Re-approved in Settings; it takes effect at the next start.
            QVERIFY(run.manager.enable(entry_of(run.manager.current(), hello_name()), &error));
        }
        {
            Run run(box);
            QCOMPARE(entry_of(run.manager.current(), hello_name()).state, PluginState::Loaded);
            run.prepare();
            QVERIFY(run.dock.restoreState(layout));
            QVERIFY(!run.dock.findDockWidget("hello")->isClosed());
            QVERIFY(run.open_hello());
            QCOMPARE(run.screen->findChild<QLineEdit*>("helloUrl")->text(), url);
        }
        CacheDatabase::instance().shutdown();
    }

    void which_files_keep_a_panel() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        QString error;
        QVERIFY(Run(box).factories.isEmpty()); // never approved
        QVERIFY(Run(box, true).factories.isEmpty());
        {
            PluginManager manager(box.config());
            QVERIFY(manager.enable(entry_of(manager.scan(), hello_name()), &error));
        }
        {
            Run run(box, true); // --no-plugins
            QVERIFY(run.manager.loaded_screens().isEmpty());
            QVERIFY(!run.open_hello());
            QVERIFY(run.text("pluginPlaceholderReason").contains("without plugins"));
        }
        {
            box.reserved << "hello"; // clash rules apply to placeholders too
            QVERIFY(Run(box, true).factories.isEmpty());
            box.reserved.clear();
        }
        {
            PluginManager manager(box.config());
            QVERIFY(manager.disable(hello_name(), &error));
        }
        QVERIFY(Run(box).factories.isEmpty()); // disabled by the user
        QVERIFY(QFile::remove(box.path(hello_name())));
        QVERIFY(Run(box).factories.isEmpty()); // gone
    }

    void plugin_screens_are_reported_under_one_key() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        PluginManager manager(box.config());
        manager.scan(); // not even approved
        using fincept::telemetry::reportable_screen_id;
        using fincept::telemetry::reportable_stall_where;
        QCOMPARE(reportable_screen_id("hello"), QString("plugin"));
        QCOMPARE(reportable_screen_id("hello#dup2"), QString("plugin"));
        QCOMPARE(reportable_stall_where("screen=hello"), QString("plugin"));
        QCOMPARE(reportable_screen_id("watchlist#dup3"), QString("watchlist"));
        QCOMPARE(reportable_stall_where("screen=dashboard"), QString("dashboard"));
        QCOMPARE(reportable_stall_where("startup"), QString("startup"));
    }

    void a_file_cannot_forge_an_approval() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        QFile forged(box.root.path() + "/plugin-approvals.json");
        QVERIFY(forged.open(QIODevice::WriteOnly));
        forged.write(QStringLiteral("{\"approved\":{\"%1\":\"%2\"}}")
                         .arg(hello_name(), file_sha256(TST_HELLO_PLUGIN))
                         .toUtf8());
        forged.close();
        PluginManager manager(box.config());
        manager.load_enabled();
        QCOMPARE(entry_of(manager.current(), hello_name()).state, PluginState::NeedsApproval);
        QVERIFY(manager.loaded_screens().isEmpty());
        // A plugin's own secrets cannot reach the record's key.
        QVERIFY(!QString(kApprovalsKey).startsWith("plugin:"));
    }

    void an_unreadable_record_loads_nothing_and_is_not_overwritten() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        QString error;
        {
            PluginManager manager(box.config());
            QVERIFY(manager.enable(entry_of(manager.scan(), hello_name()), &error));
        }
        const auto stored = [] { return SecureStorage::instance().read(kApprovalsKey).value; };
        const QString before = stored();
        FileSecretStore::failing = true;
        {
            PluginManager manager(box.config());
            manager.load_enabled();
            const PluginEntry e = entry_of(manager.current(), hello_name());
            QCOMPARE(e.state, PluginState::Unknown);
            QVERIFY(manager.loaded_screens().isEmpty());
            QCOMPARE(manager.held_screens().size(), 1); // the panel is kept
            QVERIFY(!manager.record_error().isEmpty());
            QVERIFY(!manager.enable(e, &error));
            QVERIFY(!manager.disable(hello_name(), &error));
        }
        FileSecretStore::failing = false;
        QCOMPARE(stored(), before);
        // Damaged is unreadable too, not "nothing approved".
        QVERIFY(SecureStorage::instance().store(kApprovalsKey, "not json").is_ok());
        PluginManager manager(box.config());
        QCOMPARE(entry_of(manager.scan(), hello_name()).state, PluginState::Unknown);
        QVERIFY(!manager.disable(hello_name(), &error));
        QCOMPARE(stored(), QString("not json"));
    }

    void a_crash_is_recorded_once_the_record_can_be_read() {
        Sandbox box;
        box.add(TST_CRASHING_PLUGIN, crashing_name());
        QString error;
        {
            PluginManager manager(box.config());
            QVERIFY(manager.enable(entry_of(manager.scan(), crashing_name()), &error));
        }
        QProcess child;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("TST_PLUGIN_CRASH", "1");
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), {"--load-plugins", box.root.path()});
        QVERIFY(child.waitForFinished(30000));
        QCOMPARE(child.exitCode(), 3);

        FileSecretStore::failing = true;
        {
            PluginManager manager(box.config());
            manager.load_enabled();
            QVERIFY(manager.loaded_screens().isEmpty());
        }
        FileSecretStore::failing = false;
        PluginManager manager(box.config());
        manager.load_enabled();
        QCOMPARE(entry_of(manager.current(), crashing_name()).state, PluginState::Crashed);
    }

    void a_built_in_screen_id_is_rejected() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, hello_name());
        box.reserved << "hello";
        PluginManager manager(box.config());
        const PluginEntry e = entry_of(manager.scan(), hello_name());
        QCOMPARE(e.state, PluginState::Rejected);
        QVERIFY2(e.error.contains("already a screen"), qPrintable(e.error));
    }

    void duplicate_ids_are_rejected_and_an_approved_file_keeps_its_id() {
        Sandbox box;
        box.add(TST_HELLO_PLUGIN, "a_" + hello_name());
        box.add(TST_HELLO_PLUGIN, "b_" + hello_name());
        PluginManager manager(box.config());
        for (const PluginEntry& e : manager.scan()) {
            QCOMPARE(e.state, PluginState::Rejected);
            QVERIFY2(e.error.contains("also used by"), qPrintable(e.error));
        }
        QString error;
        QVERIFY(write_approvals({{{"a_" + hello_name(), file_sha256(TST_HELLO_PLUGIN)}}, {}}, &error));
        QCOMPARE(entry_of(manager.scan(), "a_" + hello_name()).state, PluginState::Enabled);
        QCOMPARE(entry_of(manager.scan(), "b_" + hello_name()).state, PluginState::Rejected);
    }

    void a_plugin_that_died_while_loading_is_skipped() {
        Sandbox box;
        box.add(TST_CRASHING_PLUGIN, crashing_name());
        QString error;
        {
            PluginManager manager(box.config());
            QVERIFY(manager.enable(entry_of(manager.scan(), crashing_name()), &error));
        }
        QProcess child;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("TST_PLUGIN_CRASH", "1");
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), {"--load-plugins", box.root.path()});
        QVERIFY(child.waitForFinished(30000));
        QCOMPARE(child.exitCode(), 3);

        PluginManager next(box.config());
        next.load_enabled();
        QCOMPARE(entry_of(next.current(), crashing_name()).state, PluginState::Crashed);
        QVERIFY(next.loaded_screens().isEmpty());
        QCOMPARE(next.held_screens().size(), 1); // its panel is kept

        // Still skipped the start after, until the user enables it again.
        PluginManager later(box.config());
        later.load_enabled();
        QCOMPARE(entry_of(later.current(), crashing_name()).state, PluginState::Crashed);
        QVERIFY(later.enable(entry_of(later.scan(), crashing_name()), &error));
        PluginManager again(box.config());
        again.load_enabled();
        QCOMPARE(entry_of(again.current(), crashing_name()).state, PluginState::Loaded);
    }

    void a_load_in_another_running_terminal_is_not_a_crash() {
        Sandbox box;
        box.add(TST_CRASHING_PLUGIN, crashing_name());
        QString error;
        PluginManager manager(box.config());
        QVERIFY(manager.enable(entry_of(manager.scan(), crashing_name()), &error));
        QVERIFY(QDir(box.root.path()).mkpath("plugin-loading"));
        QLockFile other(box.root.path() + "/plugin-loading/" + crashing_name() + ".lock");
        other.setStaleLockTime(0);
        QVERIFY(other.tryLock(0));
        manager.load_enabled();
        QCOMPARE(entry_of(manager.current(), crashing_name()).state, PluginState::Loaded);
    }

    void settings_and_secrets_are_per_plugin() {
        FakeStores stores;
        FakeTheme theme;
        const auto one = make_host_services("one", fake_backends(stores, theme));
        const auto two = make_host_services("two", fake_backends(stores, theme));
        QVERIFY(one->settings().write("url", "a"));
        QVERIFY(one->secrets().write("token", "s1"));
        QVERIFY(two->secrets().write("token", "s2"));
        QCOMPARE(one->secrets().value("token"), QString("s1"));
        QCOMPARE(two->secrets().value("token"), QString("s2"));
        QCOMPARE(two->settings().read("url").status, Stored::Status::Missing);
        QCOMPARE(stores.secrets.keys().size(), 2);
        QVERIFY(stores.secrets.contains("plugin:one:token"));
        QVERIFY(stores.settings.contains("plugin.one.url"));

        // A key that spells another plugin's or the terminal's name stays inside.
        stores.secrets.insert("terminal_token", "terminal");
        stores.settings.insert("general.language", "en");
        QCOMPARE(two->secrets().read("terminal_token").status, Stored::Status::Missing);
        QCOMPARE(two->secrets().read("plugin:one:token").status, Stored::Status::Missing);
        QCOMPARE(two->settings().read("general.language").status, Stored::Status::Missing);
        QVERIFY(two->settings().write("general.language", "xx"));
        QCOMPARE(stores.settings.value("general.language"), QString("en"));
        QVERIFY(!two->settings().write("", "x"));
        QCOMPARE(two->query_service("anything/1"), nullptr);
    }

    void http_redirects_bad_urls_and_context_lifetime() {
        FakeStores stores;
        FakeTheme theme;
        const auto host = make_host_services("net", fake_backends(stores, theme));
        OneShotServer target(kOk);
        OneShotServer redirect("HTTP/1.1 302 Found\r\nLocation: " + target.url().toEncoded() +
                               "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        QObject context;
        plugin::HttpRequest request;
        request.url = redirect.url();
        request.headers = {{"Authorization", "Bearer t"}};
        request.follow_redirects = false;
        int calls = 0;
        plugin::HttpReply got;
        const auto keep = [&](const plugin::HttpReply& r) {
            got = r;
            ++calls;
        };
        host->http().send(request, &context, keep);
        QTRY_COMPARE(calls, 1);
        QCOMPARE(got.status, 302);
        QVERIFY(!got.ok());
        QVERIFY(!got.header("location").isEmpty());
        QVERIFY(target.requests.isEmpty());

        request.url = QUrl("file:///etc/hosts");
        host->http().send(request, &context, keep);
        QCOMPARE(calls, 1); // never from inside send()
        QTRY_COMPARE(calls, 2);
        QVERIFY(!got.ok() && got.status == 0 && got.body.isEmpty());

        auto* gone = new QObject;
        host->http().get(target.url(), {}, gone, keep);
        delete gone;
        QTRY_VERIFY(!target.requests.isEmpty());
        QTest::qWait(200);
        QCOMPARE(calls, 2);

        OneShotServer post_server(kOk);
        host->http().post(post_server.url(), {{"Content-Type", "text/plain"}}, "body", &context, keep);
        QTRY_COMPARE(calls, 3);
        QVERIFY(got.ok());
        QVERIFY(post_server.requests.startsWith("POST "));
    }

    void the_agent_is_offered_by_iid_and_only_with_a_backend() {
        FakeStores stores;
        FakeTheme theme;
        HostBackends b = fake_backends(stores, theme);
        auto without = make_host_services("one", b);
        QVERIFY(!without->query_service(FINCEPT_PLUGIN_AGENT_IID));

        FakeAgent fake;
        fake.wire(b);
        auto host = make_host_services("one", b);
        QVERIFY(agent_of(*host));
        QVERIFY(!host->query_service("in.fincept.terminal.Agent/2"));
        QVERIFY(!host->query_service(""));
        QVERIFY(!host->query_service(nullptr));
        QCOMPARE(agent_of(*host)->model(), QString("fake-model"));
        QVERIFY(agent_of(*host)->available(nullptr));
        fake.why_not = "Not now.";
        QString why;
        QVERIFY(!agent_of(*host)->available(&why));
        QCOMPARE(why, QString("Not now."));
    }

    void an_agent_reply_comes_later_and_once() {
        FakeStores stores;
        FakeTheme theme;
        FakeAgent fake;
        HostBackends b = fake_backends(stores, theme);
        fake.wire(b);
        auto host = make_host_services("one", b);
        plugin::IAgent* agent = agent_of(*host);
        QObject context;
        QList<plugin::AgentReply> got;
        const auto keep = [&got](const plugin::AgentReply& r) { got << r; };

        QCOMPARE(agent->run({}, nullptr, keep), 0ULL);
        QCOMPARE(agent->run({}, &context, {}), 0ULL);
        QVERIFY(fake.runs.isEmpty());

        const quint64 id = agent->run({"be brief", "why?"}, &context, keep);
        QVERIFY(id != 0);
        QCOMPARE(fake.runs.size(), 1);
        QCOMPARE(fake.runs.first()->request.instructions, QString("be brief"));
        QCOMPARE(fake.runs.first()->request.prompt, QString("why?"));
        fake.answer(0, "because");
        fake.answer(0, "again");
        QVERIFY(got.isEmpty());
        QTRY_COMPARE(got.size(), 1);
        QVERIFY(got.first().ok);
        QCOMPARE(got.first().text, QString("because"));
        agent->cancel(id); // over already
        QTest::qWait(20);
        QCOMPARE(got.size(), 1);
        QVERIFY(!fake.runs.first()->stopped);

        fake.answer_at_once = true; // still not from inside run()
        agent->run({}, &context, keep);
        QCOMPARE(got.size(), 1);
        QTRY_COMPARE(got.size(), 2);
        QCOMPARE(got.last().text, QString("at once"));

        fake.answer_at_once = false;
        fake.why_not = "Sign in first.";
        agent->run({}, &context, keep);
        QCOMPARE(got.size(), 2);
        QTRY_COMPARE(got.size(), 3);
        QVERIFY(!got.last().ok && !got.last().cancelled);
        QCOMPARE(got.last().error, QString("Sign in first."));
        QCOMPARE(fake.runs.size(), 2); // nothing was started
    }

    void a_destroyed_context_stops_the_run_without_a_reply() {
        FakeStores stores;
        FakeTheme theme;
        FakeAgent fake;
        HostBackends b = fake_backends(stores, theme);
        fake.wire(b);
        auto host = make_host_services("one", b);
        int calls = 0;
        const auto count = [&calls](const plugin::AgentReply&) { ++calls; };

        auto context = std::make_unique<QObject>();
        agent_of(*host)->run({}, context.get(), count);
        context.reset();
        QVERIFY(fake.runs.at(0)->stopped);

        context = std::make_unique<QObject>(); // gone after the end, before the reply
        agent_of(*host)->run({}, context.get(), count);
        fake.answer(1, "late");
        context.reset();
        QVERIFY(!fake.runs.at(1)->stopped);
        QTest::qWait(20);
        QCOMPARE(calls, 0);
    }

    void a_run_is_cancelled_by_its_own_plugin_only() {
        FakeStores stores;
        FakeTheme theme;
        FakeAgent fake;
        HostBackends b = fake_backends(stores, theme);
        fake.wire(b);
        auto one = make_host_services("one", b);
        auto two = make_host_services("two", b);
        QObject context;
        QList<plugin::AgentReply> got;
        const auto keep = [&got](const plugin::AgentReply& r) { got << r; };

        const quint64 id = agent_of(*one)->run({}, &context, keep);
        const quint64 other = agent_of(*two)->run({}, &context, keep);
        QVERIFY(id != other);
        agent_of(*two)->cancel(id);
        agent_of(*one)->cancel(other);
        QVERIFY(!fake.runs.at(0)->stopped && !fake.runs.at(1)->stopped);

        agent_of(*one)->cancel(id);
        QVERIFY(fake.runs.at(0)->stopped);
        QVERIFY(!fake.runs.at(1)->stopped);
        QVERIFY(got.isEmpty());
        QTRY_COMPARE(got.size(), 1);
        QVERIFY(got.first().cancelled && !got.first().ok);
        QTest::qWait(20);
        QCOMPARE(got.size(), 1);

        fake.answer(1, "done"); // cancelled before the answer was delivered
        agent_of(*two)->cancel(other);
        QTRY_COMPARE(got.size(), 2);
        QVERIFY(got.last().cancelled && got.last().text.isEmpty());
    }

    void an_agent_run_times_out() {
        FakeStores stores;
        FakeTheme theme;
        FakeAgent fake;
        HostBackends b = fake_backends(stores, theme);
        fake.wire(b);
        auto host = make_host_services("one", b);
        QObject context;
        QList<plugin::AgentReply> got;
        plugin::AgentRequest request;
        request.timeout_ms = 20;
        agent_of(*host)->run(request, &context, [&got](const plugin::AgentReply& r) { got << r; });
        QTRY_COMPARE(got.size(), 1);
        QVERIFY(fake.runs.first()->stopped);
        QVERIFY(!got.first().ok && !got.first().cancelled);
        QVERIFY2(got.first().error.contains("did not answer"), qPrintable(got.first().error));
        fake.answer(0, "too late");
        QTest::qWait(20);
        QCOMPARE(got.size(), 1);
    }

    void added_screens_are_found_by_command_search() {
        QVERIFY(command::seed::screen_title("hello").isEmpty());
        command::seed::add_screen({"hello", "Hello Plugin", {"hi"}, {"sample"}, "A sample"});
        QCOMPARE(command::seed::screen_title("hello"), QString("Hello Plugin"));
        bool found = false;
        for (const auto& item : command::seed::screen_items()) {
            if (item.id == "screen:hello") {
                found = true;
                QCOMPARE(item.aliases, QStringList{"hi"});
                QCOMPARE(item.screen_id, QString("hello"));
            }
        }
        QVERIFY(found);
        QVERIFY(dock_instance::is_single_instance_type("hello"));
        dock_instance::plugin_multi_instance_types() << "hello";
        QVERIFY(!dock_instance::is_single_instance_type("hello#dup2"));
        dock_instance::plugin_multi_instance_types().clear();
    }

    // The router only prepares panels it has a factory for, so a layout saved
    // with a plugin screen reaches ADS with a name it does not know.
    void a_saved_layout_restores_without_the_plugin() {
        const auto make = [](ads::CDockManager& manager, const QString& id) {
            auto* dock = new ads::CDockWidget(&manager, id);
            dock->setObjectName(id);
            dock->setWidget(new QLabel(id));
            return dock;
        };
        QByteArray layout;
        {
            QWidget window;
            ads::CDockManager manager(&window);
            manager.addDockWidget(ads::LeftDockWidgetArea, make(manager, "dashboard"));
            manager.addDockWidget(ads::RightDockWidgetArea, make(manager, "hello"));
            layout = manager.saveState();
        }
        QWidget window;
        ads::CDockManager manager(&window);
        auto* dashboard = make(manager, "dashboard");
        manager.addDockWidget(ads::CenterDockWidgetArea, dashboard);
        QVERIFY(manager.restoreState(layout));
        QVERIFY(!dashboard->isClosed());
        QVERIFY(!manager.findDockWidget("hello"));
    }
};

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    // The child of the crash test: load what is enabled under <root> and leave.
    if (argc == 3 && qstrcmp(argv[1], "--load-plugins") == 0) {
        static FakeStores stores;
        static FakeTheme theme;
        const QString root = QString::fromLocal8Bit(argv[2]);
        PluginManager::Config c;
        c.plugin_dir = root + "/plugins";
        c.state_dir = root;
        FileSecretStore::use(root + "/secure-store");
        c.make_host = [](const QString& id) { return make_host_services(id, fake_backends(stores, theme)); };
        PluginManager manager(c);
        manager.load_enabled();
        return 0;
    }
    TestPluginHost test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_plugin_host.moc"
