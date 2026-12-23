// The plugin loader: metadata rules, what is refused, approval by SHA-256, link
// refusal, crash skip, per-plugin keys, and a real load of the sample plugin
// (examples/plugins/hello) and of a test plugin that dies while loading.

#include "app/DockInstanceGuard.h"
#include "core/command/CommandSeed.h"
#include "plugins/HostServicesImpl.h"
#include "plugins/PluginManager.h"
#include "plugins/PluginStore.h"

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

/// A throwaway data folder with a plugins folder in it.
struct Sandbox {
    QTemporaryDir root;
    FakeStores stores;
    FakeTheme theme;
    QStringList reserved;
    std::function<void()> during_scan;

    Sandbox() { QDir(root.path()).mkdir("plugins"); }
    QString dir() const { return root.path() + "/plugins"; }
    QString state() const { return root.path() + "/plugin-approvals.json"; }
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
        c.state_file = state();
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
        QVERIFY(write_approvals(box.state(), {{{hello_name(), file_sha256(outside)}}, {}}, &error));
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
        QVERIFY(write_approvals(box.state(), {{{"a_" + hello_name(), file_sha256(TST_HELLO_PLUGIN)}}, {}}, &error));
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
        stores.secrets.insert("defi_server_token", "terminal");
        stores.settings.insert("general.language", "en");
        QCOMPARE(two->secrets().read("defi_server_token").status, Stored::Status::Missing);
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
        c.state_file = root + "/plugin-approvals.json";
        c.make_host = [](const QString& id) { return make_host_services(id, fake_backends(stores, theme)); };
        PluginManager manager(c);
        manager.load_enabled();
        return 0;
    }
    TestPluginHost test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_plugin_host.moc"
