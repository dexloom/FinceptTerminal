// tst_defi_screen — the real DefiScreen widgets, driven with QTest against a loopback server:
//   * a click on a borrower row opens the Wallet tab with that address;
//   * a ranking job can be cancelled; a token that may not (403) loses the button and the job is
//     followed to its end;
//   * nothing is polled while the page is not visible, and closing the screen with a request or a job
//     poll in flight is harmless;
//   * the live view asks one request at a time, only while shown, keeps the user's place, and stops
//     on an error, a protocol change and a server that has no live view;
//   * the SERVER dialog stores, keeps and removes the URL and the token.
// Settings are the in-memory stub and secure storage is the real facade over an in-memory backend:
// nothing is read from or written to this computer's data folder or secret store.
#include "screens/defi/DefiBorrowersPage.h"
#include "screens/defi/DefiHistoryPanel.h"
#include "screens/defi/DefiSeriesChart.h"
#include "screens/defi/DefiLendingTab.h"
#include "screens/defi/DefiPoolsTab.h"
#include "screens/defi/DefiScreen.h"
#include "screens/defi/DefiWidgets.h"
#include "screens/defi/DefiServerDialog.h"
#include "screens/defi/DefiWalletTab.h"

#include "core/telemetry/ClientInfo.h"
#include "core/telemetry/UsageReporter.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/secure/SecureStorage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTabWidget>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkRequest>
#include <QScrollBar>
#include <QHeaderView>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtTest>

// ── Stubs: telemetry (Fincept API only) and the secret backend ──
namespace fincept::telemetry {
void ClientInfo::apply_headers(QNetworkRequest&) {}
void UsageReporter::note_http_error(const QUrl&, int, int, const QString&) {}
} // namespace fincept::telemetry

namespace {
QHash<QString, QString> g_secrets;

class MemoryBackend : public fincept::ISecretBackend {
  public:
    fincept::SecretRead read(const QString& key) override {
        fincept::SecretRead r;
        if (!g_secrets.contains(key))
            return r; // default: not found
        r.status = fincept::SecretRead::Status::Found;
        r.value = g_secrets.value(key);
        return r;
    }
    fincept::Result<void> write(const QString& key, const QString& value) override {
        g_secrets.insert(key, value);
        return fincept::Result<void>::ok();
    }
    fincept::Result<void> erase(const QString& key) override {
        g_secrets.remove(key);
        return fincept::Result<void>::ok();
    }
    fincept::Result<void> erase_all() override {
        g_secrets.clear();
        return fincept::Result<void>::ok();
    }
};
} // namespace

namespace fincept {
std::unique_ptr<ISecretBackend> make_default_secret_backend() {
    return std::make_unique<MemoryBackend>();
}
} // namespace fincept

using namespace fincept::screens;
using fincept::services::defi::DefiServerConfig;

namespace {

const char* kUser = "0xae9f7554b98d485de0b6ec8b8954a43f90c451a9";

QByteArray fixture(const char* name) {
    QFile file(QStringLiteral(FINCEPT_SOURCE_DIR "/tests/data/defi/%1.json").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// Answers by path. `jobs` turns the ranking into a job; `hold` keeps matching requests unanswered.
class FakeServer : public QObject {
  public:
    bool start() {
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = server_.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                    const QByteArray request = s->readAll();
                    if (request.contains("\r\n\r\n"))
                        handle(s, request);
                });
            }
        });
        return server_.listen(QHostAddress::LocalHost, 0);
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()); }
    int count(const QByteArray& start) const {
        int n = 0;
        for (const QByteArray& r : requests)
            n += r.startsWith(start);
        return n;
    }
    void release() {
        for (const auto& [socket, body] : std::as_const(held))
            if (socket)
                answer(socket, 200, body);
        held.clear();
    }

    QList<QByteArray> requests;
    bool jobs = false;
    bool job_done = false;
    bool old_server = false; ///< without row descriptions and USD ordering
    QByteArray chains = R"({"chains":[{"chain":1,"protocols":["aave-v3","uniswap","morpho","curve"]}]})";
    QJsonObject v4; ///< added to the pool list
    QByteArray indexes = R"({"indexes":[{"index":"aave-v3-borrowers","checkpoint_block":1000,"blocks_covered":1000,"start_block":1,"job":null},{"index":"morpho-borrowers","checkpoint_block":1000,"blocks_covered":1000,"start_block":1,"job":null}]})";
    QByteArray unavailable; ///< requests containing this answer 503 with `unavailable_msg`
    QByteArray unavailable_msg;
    int delete_status = 200;
    int audit_mismatches = 0; ///< put into live answers
    int live_rows = 0;        ///< more rows for live answers, so the table scrolls
    QByteArray hold; ///< requests whose line contains this are not answered until release()
    QList<QPair<QPointer<QTcpSocket>, QByteArray>> held;

  private:
    void handle(QTcpSocket* s, const QByteArray& request) {
        requests << request;
        const QByteArray line = request.left(request.indexOf('\r'));
        int status = 200;
        QByteArray body = "{}";
        if (line.startsWith("DELETE /defi/v1/jobs/")) {
            status = delete_status;
            body = status == 200 ? R"({"cancelled":true})" : R"({"code":403,"error":"forbidden","msg":"write role"})";
        } else if (line.contains("/history?")) {
            if (jobs && !job_done) {
                status = 202;
                body = R"({"job_id":7,"status":"/defi/v1/jobs/7"})";
            } else {
                body = fixture(line.contains("/aave-v3/") ? "history_aave"
                               : line.contains("/morpho/") ? "history_morpho"
                                                           : "history_pool");
            }
        } else if (line.contains("/aave-v4/reserves ")) {
            body = fixture("reserves_v4");
        } else if (line.contains("/reserves ")) {
            body = fixture("reserves");
        } else if (line.contains("/morpho/markets?")) {
            body = fixture("markets");
        } else if (line.contains("/jobs/")) {
            body = job_done ? R"({"id":7,"state":"done","done":10,"total":10})"
                            : R"({"id":7,"state":"running","done":3,"total":10})";
        } else if (line.contains("/indexes ")) {
            body = indexes;
        } else if (line.contains("/head ")) {
            body = R"({"chain":1,"block":1100,"data":{"number":1100,"finalized":{"number":1000}}})";
        } else if (line.contains("/borrowers")) {
            if (jobs && !job_done) {
                status = 202;
                body = R"({"job_id":7,"status":"/defi/v1/jobs/7"})";
            } else if (line.contains("sort=debt_usd") && old_server) {
                status = 400;
                body = R"({"code":400,"error":"bad_request","msg":"sort must be hf or debt"})";
            } else if (line.contains("sort=debt_usd")) {
                body = fixture("borrowers_debt_usd");
            } else if (line.contains("live=true") && !old_server) {
                body = live_answer();
            } else if (line.contains("/morpho/")) {
                body = fixture(old_server ? "borrowers_morpho" : "borrowers_described");
            } else {
                body = fixture("borrowers_aave");
            }
        } else if (line.contains("/wallets/")) {
            body = fixture("wallet");
        } else if (line.contains("/chains")) {
            body = chains;
        } else if (line.contains("/pools?") && line.contains("protocol=uniswap_v4")) {
            body = fixture("pools_v4_page");
        } else if (line.contains("/pools?")) {
            QJsonObject root = QJsonDocument::fromJson(fixture("pools_v2_v3")).object();
            if (!v4.isEmpty()) {
                QJsonObject data = root.value("data").toObject();
                data.insert("v4", v4);
                root.insert("data", data);
            }
            body = QJsonDocument(root).toJson(QJsonDocument::Compact);
        }
        if (!unavailable.isEmpty() && line.contains(unavailable)) {
            status = 503;
            body = R"({"code":503,"error":"unavailable","msg":")" + unavailable_msg + R"("})";
        }
        if (!hold.isEmpty() && line.contains(hold)) {
            held.append({s, body});
            return;
        }
        answer(s, status, body);
    }
    /// The recorded v4 ranking, its first wallet also in a second spoke.
    QByteArray live_answer() const {
        QJsonObject root = QJsonDocument::fromJson(fixture("borrowers_v4_live")).object();
        QJsonObject data = root.value("data").toObject();
        QJsonArray rows = data.value("borrowers").toArray();
        QJsonObject again = rows.at(0).toObject();
        again["spoke"] = rows.at(1).toObject().value("spoke");
        again["spoke_name"] = rows.at(1).toObject().value("spoke_name");
        rows.append(again);
        for (int i = 0; i < live_rows; ++i) {
            QJsonObject more = rows.at(2).toObject();
            more["user"] = QStringLiteral("0x%1").arg(i, 40, 16, QLatin1Char('0'));
            rows.append(more);
        }
        data["borrowers"] = rows;
        QJsonObject live = data.value("live").toObject();
        QJsonObject audit = live.value("audit").toObject();
        QJsonArray mismatches;
        for (int i = 0; i < audit_mismatches; ++i)
            mismatches.append(QJsonObject{{"user", kUser}, {"resolved_by_reread", false}});
        audit["mismatches"] = mismatches;
        audit["mismatches_total"] = audit_mismatches;
        live["audit"] = audit;
        data["live"] = live;
        root["data"] = data;
        return QJsonDocument(root).toJson(QJsonDocument::Compact);
    }
    static void answer(QTcpSocket* s, int status, const QByteArray& body) {
        s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nContent-Length: " +
                 QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        s->disconnectFromHost();
    }
    QTcpServer server_;
};

template <class T = QPushButton>
T* by_text(const QWidget* root, const QString& text) {
    const auto all = root->findChildren<T*>();
    for (T* w : all)
        if (w->text() == text && w->isVisible())
            return w;
    return nullptr;
}

void click(QAbstractButton* button) {
    QVERIFY(button);
    QTest::mouseClick(button, Qt::LeftButton);
}

QTableWidget* shown_table(const QWidget* root) {
    const auto all = root->findChildren<QTableWidget*>();
    for (QTableWidget* t : all)
        if (t->isVisible() && t->rowCount() > 0)
            return t;
    return nullptr;
}

/// Opens Lending > Borrowers and presses LOAD.
DefiBorrowersPage* load_borrowers(DefiScreen& screen) {
    screen.show_tab(1);
    screen.lending_tab()->show_page(DefiLendingTab::PageCount);
    DefiBorrowersPage* page = screen.lending_tab()->borrowers_page();
    if (QPushButton* load = by_text(page, QStringLiteral("LOAD")))
        QTest::mouseClick(load, Qt::LeftButton);
    return page;
}

bool says(const QWidget* root, const QString& part) {
    for (QLabel* label : root->findChildren<QLabel*>())
        if (label->isVisible() && label->text().contains(part))
            return true;
    return false;
}

constexpr const char* kV4Chains = R"({"chains":[{"chain":1,"protocols":["aave-v3","aave-v4","uniswap","morpho"]}]})";
constexpr const char* kLiveAsked = "GET /defi/v1/1/lending/aave-v4/borrowers?";
constexpr const char* kV4Index =
    R"({"indexes":[{"index":"aave-v4-borrowers","checkpoint_block":1000,"blocks_covered":1000,"start_block":1,"job":null}]})";

/// Lending > Borrowers on Aave v4, live ticked, with a short period.
DefiBorrowersPage* start_live(DefiScreen& screen, int interval_ms) {
    screen.resize(1400, 700);
    screen.show();
    screen.show_tab(1);
    screen.lending_tab()->show_page(DefiLendingTab::PageCount);
    DefiBorrowersPage* page = screen.lending_tab()->borrowers_page();
    page->set_live_interval(interval_ms);
    // The protocol is there once the server has listed the chain's.
    for (int i = 0; i < 100; ++i) {
        page->set_protocol(QStringLiteral("aave-v4"));
        if (by_text<QCheckBox>(page, QStringLiteral("Live")) &&
            page->findChildren<QComboBox*>().first()->currentData().toString() == QLatin1String("aave-v4"))
            break;
        QTest::qWait(20);
    }
    click(by_text<QCheckBox>(page, QStringLiteral("Live")));
    return page;
}

} // namespace

class TstDefiScreen : public QObject {
    Q_OBJECT
  private slots:
    void pool_history_follows_the_price_direction() {
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 900);
        screen.show();
        auto* pools = screen.pools_tab();
        pools->find_pools("0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2", "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48");
        QTRY_VERIFY(by_text(pools, "HISTORY"));
        const auto histories = [this]() {
            int n = 0;
            for (const QByteArray& r : std::as_const(server_->requests))
                n += r.left(r.indexOf('\r')).contains("/history?");
            return n;
        };
        QTest::qWait(200);
        QCOMPARE(histories(), 0); // not asked for while the map is shown
        click(by_text(pools, "HISTORY"));
        DefiSeriesChart* price = pools->history_panel()->main_chart();
        QTRY_VERIFY(price->isVisible());
        QCOMPARE(histories(), 1);
        QCOMPARE(price->data().times.size(), 4);
        QVERIFY(!price->data().series.at(0).values.at(1).has_value()); // the hour without swaps
        const bool was_inverted = price->data().caption.contains("USDC per WETH");
        const double high = *price->data().high.at(0), low = *price->data().low.at(0);
        pools->set_inverted(!was_inverted);
        QCOMPARE(*price->data().high.at(0), 1.0 / low); // high and low swap
        QCOMPARE(*price->data().low.at(0), 1.0 / high);
        QVERIFY(*price->data().low.at(0) <= *price->data().high.at(0));
        DefiSeriesChart* volume = pools->history_panel()->volume_chart();
        QVERIFY(volume != price && volume->isVisible());
        QCOMPARE(histories(), 1); // switching asks nothing
        click(by_text(pools->history_panel(), "7 D"));
        QTRY_COMPARE(histories(), 2);
        click(by_text(pools, "LIQUIDITY MAP"));
        QVERIFY(!price->isVisible());
    }

    void a_long_history_is_a_job() {
        server_->jobs = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), "t", {}}; }, nullptr);
        screen.resize(1200, 900);
        screen.show();
        screen.show_tab(1);
        DefiLendingTab* lending = screen.lending_tab();
        QTRY_VERIFY(shown_table(lending));
        QTableWidget* table = shown_table(lending);
        QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, table->visualItemRect(table->item(0, 0)).center());
        DefiHistoryPanel* panel = lending->rates_panel(DefiLendingTab::Reserves);
        QTRY_VERIFY(by_text(panel, "CANCEL"));
        server_->job_done = true;
        QTRY_VERIFY_WITH_TIMEOUT(panel->main_chart()->isVisible(), 8000);
        QCOMPARE(panel->main_chart()->data().series.size(), 2); // supply and borrow, one axis
        // Asked again with the window the job was made for.
        QByteArrayList asked;
        for (const QByteArray& r : std::as_const(server_->requests)) {
            const QByteArray line = r.left(r.indexOf('\r'));
            if (line.contains("/history?"))
                asked << line;
        }
        QCOMPARE(asked.size(), 2);
        QCOMPARE(asked.at(0), asked.at(1));
    }

    void a_market_row_shows_its_rates() {
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 900);
        screen.show();
        screen.show_tab(1);
        DefiLendingTab* lending = screen.lending_tab();
        lending->show_page(DefiLendingTab::Markets);
        DefiHistoryPanel* panel = lending->rates_panel(DefiLendingTab::Markets);
        QTRY_VERIFY(shown_table(lending));
        QTableWidget* table = shown_table(lending);
        QVERIFY(!panel->isVisible());
        const QString id = table->item(0, 0)->data(Qt::UserRole).toString();
        QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, table->visualItemRect(table->item(0, 0)).center());
        QTRY_VERIFY(panel->main_chart()->isVisible());
        QVERIFY(server_->count("GET /defi/v1/1/lending/morpho/markets/" + id.toUtf8() + "/history?") == 1);
        click(by_text(lending, "CLOSE"));
        QVERIFY(!panel->isVisible());
    }

    void v4_pools_load_in_pages() {
        server_->v4 = QJsonObject{{"complete", true}, {"total", 398}, {"empty", 262},
                                  {"limit", 20},      {"offset", 0},  {"returned", 20}};
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 900);
        screen.show();
        auto* pools = screen.pools_tab();
        pools->find_pools("0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2", "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48");
        QTRY_VERIFY(by_text(pools, "LOAD MORE V4"));
        const auto says = [pools](const QString& part) {
            for (QLabel* label : pools->findChildren<QLabel*>())
                if (label->text().contains(part))
                    return true;
            return false;
        };
        QVERIFY(says("of 398 shown (262 are empty)"));
        auto* table = pools->findChild<QTableWidget*>();
        const int rows = table->rowCount();
        click(by_text(pools, "LOAD MORE V4"));
        QTRY_VERIFY(table->rowCount() > rows);
        QByteArray paged;
        for (const QByteArray& r : std::as_const(server_->requests))
            if (r.contains("protocol=uniswap_v4"))
                paged = r.left(r.indexOf('\r'));
        QVERIFY2(paged.contains("&offset=20 "), paged.constData());
    }

    void borrower_filters_reach_the_server() {
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 800);
        screen.show();
        DefiBorrowersPage* page = load_borrowers(screen);
        QTRY_VERIFY(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers?") == 1);
        QVERIFY(!server_->requests.last().contains("min_debt")); // the server's default
        QLineEdit* min_debt = nullptr;
        for (QLineEdit* edit : page->findChildren<QLineEdit*>())
            if (edit->accessibleName() == "Debt at least")
                min_debt = edit;
        QVERIFY(min_debt);
        min_debt->setText("0");
        QVERIFY(by_text<QCheckBox>(page, "Hide bad debt"));
        by_text<QCheckBox>(page, "Hide bad debt")->setChecked(true);
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers?") == 2);
        const QByteArray line = server_->requests.last().left(server_->requests.last().indexOf('\r'));
        QVERIFY2(line.contains("&min_debt=0&bad_debt=exclude"), line.constData());
    }

    void a_ranking_without_an_index_is_asked_about_first() {
        server_->indexes = R"({"indexes":[{"index":"aave-v3-borrowers","checkpoint_block":null,"blocks_covered":0,"start_block":1,"job":null}]})";
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 800);
        screen.show();
        DefiBorrowersPage* page = load_borrowers(screen);
        QTRY_VERIFY(by_text(page, "BUILD INDEX AND LOAD"));
        QTest::qWait(300);
        QCOMPARE(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers?"), 0); // nothing started
        click(by_text(page, "BUILD INDEX AND LOAD"));
        QTRY_COMPARE(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers?"), 1);
    }

    void a_partly_built_index_is_asked_about_too() {
        server_->indexes = R"({"indexes":[{"index":"aave-v3-borrowers","checkpoint_block":500,"blocks_covered":500,"start_block":1,"job":{"id":3}}]})";
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 800);
        screen.show();
        DefiBorrowersPage* page = load_borrowers(screen);
        QTRY_VERIFY(by_text(page, "BUILD INDEX AND LOAD"));
        QCOMPARE(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers?"), 0);
    }

    void node_failures_are_said_in_words() {
        using fincept::services::defi::DefiError;
        const QString raw = "provider bsc-archive throttled: HTTP 429, code -32000: rate-limited";
        QVERIFY(!defi_error_text(DefiError{false, 503, raw, {}}).contains("provider"));
        QVERIFY(!defi_error_text(DefiError{false, 0, raw, {}}).contains("429")); // a failed job
        QVERIFY(defi_error_text(DefiError{false, 503, "unavailable: Morpho API: chain 56 is not covered: POST /x", {}})
                    .startsWith("Morpho's API does not cover"));
        QVERIFY(!defi_error_text(DefiError{false, 503, "provider a capability limit (x): y", {}}).contains("HTTP"));
        QCOMPARE(defi_error_text(DefiError{false, 400, "bad request: x", {}}), QString("HTTP 400: bad request: x"));
    }

    void a_network_switch_drops_what_is_on_its_way() {
        server_->chains = R"({"chains":[{"chain":1,"protocols":["aave-v3","uniswap","morpho","curve"]},)"
                          R"({"chain":8453,"protocols":["aave-v3","uniswap","morpho","curve"]}]})";
        server_->hold = "/pools?";
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 800);
        screen.show();
        QComboBox* chain = nullptr;
        for (QComboBox* combo : screen.findChildren<QComboBox*>())
            if (combo->accessibleName() == "Chain")
                chain = combo;
        QTRY_COMPARE(chain->count(), 2);
        screen.pools_tab()->find_pools("0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2",
                                       "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48");
        QTRY_COMPARE(server_->held.size(), 1);
        chain->setCurrentIndex(1);
        emit chain->activated(1);
        server_->release();
        QTest::qWait(400);
        auto* table = screen.pools_tab()->findChild<QTableWidget*>();
        QCOMPARE(table->rowCount(), 0); // Ethereum's answer is not shown as Base's
    }

    void morpho_rows_name_the_market_and_mark_abandoned_ones() {
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1400, 900);
        screen.show();
        screen.show_tab(1);
        screen.lending_tab()->show_page(DefiLendingTab::PageCount);
        DefiBorrowersPage* page = screen.lending_tab()->borrowers_page();
        page->set_protocol("morpho");
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(shown_table(page));
        QTableWidget* table = shown_table(page);
        QByteArray asked = server_->requests.last().left(server_->requests.last().indexOf('\r'));
        QVERIFY2(asked.contains("&abandoned=exclude"), asked.constData());
        QCOMPARE(table->item(0, 5)->text(), QString("⚠ abandoned · lvlUSD / PT-slvlUSD-25SEP2025"));
        QCOMPARE(table->item(0, 3)->text(), QString("—")); // no price
        QVERIFY(table->item(1, 3)->text().contains("937.58"));
        QCOMPARE(table->item(1, 6)->text(), QString("91.50%"));
        QVERIFY(table->item(3, 5)->text().startsWith("DAI / 0x50d2"));
        const auto says = [page](const QString& part) {
            for (QLabel* label : page->findChildren<QLabel*>())
                if (label->text().contains(part))
                    return true;
            return false;
        };
        QVERIFY(says("fully lent out and unused"));
        QVERIFY2(page->minimumSizeHint().width() <= 1100, qPrintable(QString::number(page->minimumSizeHint().width())));

        // Across markets: ordered and filtered in USD.
        QComboBox* sort = nullptr;
        for (QComboBox* combo : page->findChildren<QComboBox*>())
            if (combo->accessibleName() == "Order")
                sort = combo;
        sort->setCurrentIndex(sort->findData("debt_usd"));
        QLineEdit* min_debt = nullptr;
        for (QLineEdit* edit : page->findChildren<QLineEdit*>())
            if (edit->accessibleName() == "Debt at least")
                min_debt = edit;
        min_debt->setText("5000");
        by_text<QCheckBox>(page, "Show abandoned markets")->setChecked(true);
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(says("1,802 debts in abandoned markets left out"));
        asked = server_->requests.last().left(server_->requests.last().indexOf('\r'));
        QVERIFY2(asked.contains("sort=debt_usd") && asked.contains("&min_debt_usd=5000") &&
                     asked.contains("&abandoned=include") && !asked.contains("&min_debt="),
                 asked.constData());
    }

    void an_older_server_is_not_taken_at_its_word() {
        server_->old_server = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1400, 900);
        screen.show();
        screen.show_tab(1);
        screen.lending_tab()->show_page(DefiLendingTab::PageCount);
        DefiBorrowersPage* page = screen.lending_tab()->borrowers_page();
        page->set_protocol("morpho");
        QLineEdit* min_debt = nullptr;
        for (QLineEdit* edit : page->findChildren<QLineEdit*>())
            if (edit->accessibleName() == "Debt at least")
                min_debt = edit;
        min_debt->setText("5000");
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(shown_table(page));
        const auto says = [page](const QString& part) {
            for (QLabel* label : page->findChildren<QLabel*>())
                if (label->isVisible() && label->text().contains(part))
                    return true;
            return false;
        };
        QVERIFY(says("the limit was not applied"));
        QCOMPARE(shown_table(page)->item(0, 3)->text(), QString("—"));

        for (QComboBox* combo : page->findChildren<QComboBox*>())
            if (combo->accessibleName() == "Order")
                combo->setCurrentIndex(combo->findData("debt_usd"));
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(says("cannot order by USD debt yet"));
    }

    void a_history_the_node_cannot_give_says_what_it_needs() {
        server_->unavailable = "/history?";
        server_->unavailable_msg = "provider bsc-archive throttled: HTTP 429, code -32000: rate-limited";
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 900);
        screen.show();
        auto* pools = screen.pools_tab();
        pools->find_pools("0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2", "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48");
        QTRY_VERIFY(by_text(pools, "HISTORY"));
        click(by_text(pools, "HISTORY"));
        QTRY_VERIFY([pools]() {
            for (QLabel* label : pools->findChildren<QLabel*>())
                if (label->isVisible() && label->text().contains("History needs a node that serves older logs."))
                    return !label->text().contains("429");
            return false;
        }());
    }

    void ranking_by_debt_is_not_limited_by_the_default_health_factor() {
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1400, 900);
        screen.show();
        screen.show_tab(1);
        screen.lending_tab()->show_page(DefiLendingTab::PageCount);
        DefiBorrowersPage* page = screen.lending_tab()->borrowers_page();
        QComboBox* sort = nullptr;
        for (QComboBox* combo : page->findChildren<QComboBox*>())
            if (combo->accessibleName() == "Order")
                sort = combo;
        QLineEdit* hf = nullptr;
        for (QLineEdit* edit : page->findChildren<QLineEdit*>())
            if (edit->accessibleName() == "Highest health factor")
                hf = edit;
        QVERIFY(sort && hf);
        const auto order = [sort](const char* key) { sort->setCurrentIndex(sort->findData(key)); };
        QCOMPARE(hf->text(), QString("1.1"));
        order("debt"); // Aave
        QCOMPARE(hf->text(), QString());
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(shown_table(page));
        QByteArray asked = server_->requests.last().left(server_->requests.last().indexOf('\r'));
        QVERIFY2(asked.contains("sort=debt") && !asked.contains("max_hf"), asked.constData());
        order("hf");
        QCOMPARE(hf->text(), QString("1.1"));

        page->set_protocol("morpho");
        order("debt_usd");
        QCOMPARE(hf->text(), QString());
        order("hf");
        QCOMPARE(hf->text(), QString("1.1"));

        // A limit the user typed is theirs, in every order.
        hf->selectAll();
        QTest::keyClicks(hf, "1.5");
        order("debt_usd");
        QCOMPARE(hf->text(), QString("1.5"));
        order("hf");
        QCOMPARE(hf->text(), QString("1.5"));
    }

    void only_the_chains_protocols_are_offered() {
        server_->chains = R"({"chains":[{"chain":1,"protocols":["aave-v3","uniswap","morpho","curve"]},)"
                          R"({"chain":56,"protocols":["aave-v3"]},{"chain":10,"protocols":["uniswap"]}]})";
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 800);
        screen.show();
        QComboBox* chain = nullptr;
        for (QComboBox* combo : screen.findChildren<QComboBox*>())
            if (combo->accessibleName() == "Chain")
                chain = combo;
        QTRY_COMPARE(chain->count(), 3);
        auto* tabs = screen.findChild<QTabWidget*>();
        auto* lending_pages = screen.lending_tab()->findChild<QTabWidget*>();
        const auto pick = [chain](int id) {
            chain->setCurrentIndex(chain->findData(id));
            emit chain->activated(chain->currentIndex());
        };
        QCOMPARE(chain->itemText(1), QString("BNB Smart Chain"));
        pick(56);
        QVERIFY(!tabs->isTabVisible(0));
        QVERIFY(tabs->isTabVisible(1));
        QVERIFY(lending_pages->isTabVisible(DefiLendingTab::Reserves));
        QVERIFY(!lending_pages->isTabVisible(DefiLendingTab::Markets));
        QVERIFY(!lending_pages->isTabVisible(DefiLendingTab::Vaults));
        QCOMPARE(screen.pools_tab()->token_a_text(), QString("WBNB"));
        screen.show_tab(1);
        QTRY_VERIFY(server_->count("GET /defi/v1/56/lending/aave-v3/reserves ") >= 1);
        QCOMPARE(server_->count("GET /defi/v1/56/lending/morpho"), 0);
        pick(10);
        QVERIFY(tabs->isTabVisible(0));
        QVERIFY(!tabs->isTabVisible(1));
        pick(1);
        QVERIFY(tabs->isTabVisible(0) && tabs->isTabVisible(1));
        QVERIFY(lending_pages->isTabVisible(DefiLendingTab::Markets));
    }

    void init() {
        server_ = std::make_unique<FakeServer>();
        QVERIFY(server_->start());
        g_secrets.clear();
        fincept::SettingsRepository::instance().remove("defi/server_url");
    }

    void borrower_row_opens_the_wallet() {
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1200, 800);
        screen.show();
        DefiBorrowersPage* page = load_borrowers(screen);
        auto* table = page->findChild<QTableWidget*>();
        QVERIFY(table);
        QTRY_VERIFY(table->rowCount() > 0 && table->isVisible());
        QCOMPARE(table->item(0, 0)->text(), QString(kUser));
        // Any cell of the row will do.
        QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, table->visualItemRect(table->item(0, 1)).center());
        QVERIFY(screen.wallet_tab()->isVisible());
        QCOMPARE(screen.wallet_tab()->findChild<QLineEdit*>()->text(), QString(kUser));
        const QByteArray asked = "GET /defi/v1/1/wallets/" + QByteArray(kUser) + "/positions ";
        QTRY_COMPARE(server_->count(asked), 1);
    }

    void a_job_can_be_cancelled() {
        server_->jobs = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), "t", {}}; }, nullptr);
        screen.show();
        DefiBorrowersPage* page = load_borrowers(screen);
        QTRY_VERIFY(by_text(page, "CANCEL"));
        QTRY_VERIFY(server_->count("GET /defi/v1/jobs/7 ") >= 1);
        click(by_text(page, "CANCEL"));
        QTRY_COMPARE(server_->count("DELETE /defi/v1/jobs/7 "), 1);
        QTRY_VERIFY(!by_text(page, "CANCEL"));
        QVERIFY(by_text<QLabel>(page, "Cancelled"));
        const int polls = server_->count("GET /defi/v1/jobs/7 ");
        QTest::qWait(3000); // longer than the poll interval
        QCOMPARE(server_->count("GET /defi/v1/jobs/7 "), polls);
    }

    void a_read_only_token_cannot_cancel() {
        server_->jobs = true;
        server_->delete_status = 403;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), "t", {}}; }, nullptr);
        screen.show();
        DefiBorrowersPage* page = load_borrowers(screen);
        QTRY_VERIFY(by_text(page, "CANCEL"));
        click(by_text(page, "CANCEL"));
        QTRY_VERIFY(!by_text(page, "CANCEL"));
        server_->job_done = true; // and it is still followed to the ranking
        auto* table = page->findChild<QTableWidget*>();
        QTRY_VERIFY_WITH_TIMEOUT(table->rowCount() > 0 && table->isVisible(), 8000);
    }

    void no_polling_while_not_visible() {
        server_->jobs = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.show();
        load_borrowers(screen);
        QTRY_VERIFY(server_->count("GET /defi/v1/jobs/7 ") >= 1);

        screen.show_tab(0); // another tab
        int polls = server_->count("GET /defi/v1/jobs/7 ");
        QTest::qWait(5500);
        QCOMPARE(server_->count("GET /defi/v1/jobs/7 "), polls);
        screen.show_tab(1);
        QTRY_VERIFY(server_->count("GET /defi/v1/jobs/7 ") > polls);

        screen.hide(); // the whole screen
        QTest::qWait(300);
        polls = server_->count("GET /defi/v1/jobs/7 ");
        QTest::qWait(5500);
        QCOMPARE(server_->count("GET /defi/v1/jobs/7 "), polls);
        screen.show();
        QTRY_VERIFY(server_->count("GET /defi/v1/jobs/7 ") > polls);
    }

    void leaving_while_a_reply_is_on_its_way() {
        // The job answers "done" after the tab was left: the ranking is asked for on return, not before.
        server_->jobs = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.show();
        server_->hold = "/jobs/";
        DefiBorrowersPage* page = load_borrowers(screen);
        QTRY_COMPARE(server_->held.size(), 1);
        screen.show_tab(0);
        server_->job_done = true;
        server_->held[0].second = R"({"id":7,"state":"done"})";
        server_->release();
        QTest::qWait(500);
        QCOMPARE(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers"), 1);
        server_->hold.clear();
        screen.show_tab(1);
        auto* table = page->findChild<QTableWidget*>();
        QTRY_VERIFY(table->rowCount() > 0);
    }

    void closing_with_requests_in_flight() {
        server_->jobs = true;
        auto screen = std::make_unique<DefiScreen>(
            [this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen->show();
        server_->hold = "/pools?";
        screen->pools_tab()->find_pools("0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48",
                                        "0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2");
        QTRY_COMPARE(server_->held.size(), 1);
        screen->show_tab(1);
        server_->hold = "/jobs/";
        load_borrowers(*screen);
        QTRY_COMPARE(server_->held.size(), 2);
        screen.reset();
        const int requests = server_->requests.size();
        server_->release();
        QTest::qWait(3500);
        QCOMPARE(server_->requests.size(), requests);
    }

    void live_is_off_until_ticked_and_v4_names_the_spoke() {
        server_->chains = kV4Chains;
        server_->indexes = kV4Index;
        server_->audit_mismatches = 0;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        DefiBorrowersPage* page = start_live(screen, 200);
        QTRY_VERIFY(shown_table(page));
        QTableWidget* table = shown_table(page);
        QCOMPARE(table->horizontalHeaderItem(5)->text(), QString("Spoke"));
        QVERIFY(!table->isColumnHidden(5));
        QCOMPARE(table->item(0, 5)->text(), QString("Main"));
        QCOMPARE(table->item(4, 0)->text(), table->item(0, 0)->text()); // one wallet, two spokes
        QVERIFY(table->item(4, 5)->text() != table->item(0, 5)->text());
        QVERIFY(says(page, "Audit: 50 checked, 0 mismatches"));
        QVERIFY(says(page, "Live · Block"));
        QTRY_VERIFY(server_->count(kLiveAsked) >= 3); // refreshed by itself
        QVERIFY(server_->requests.last().contains("&live=true"));
        QVERIFY2(page->minimumSizeHint().width() <= 1100, qPrintable(QString::number(page->minimumSizeHint().width())));

        server_->audit_mismatches = 2;
        QTRY_VERIFY(says(page, "⚠ Audit: 50 checked, 2 differ"));
        QVERIFY(!says(page, "0 mismatches"));

        click(by_text<QCheckBox>(page, "Live"));
        const int asked = server_->count(kLiveAsked);
        QTest::qWait(700);
        QCOMPARE(server_->count(kLiveAsked), asked);
        QVERIFY(!page->refresh_scheduled());
        QVERIFY(shown_table(page)); // the rows stay
        QVERIFY(!says(page, "Audit"));
        QVERIFY(!says(page, "Live ·"));
    }

    void the_spoke_filter_reaches_the_server() {
        server_->chains = kV4Chains;
        server_->indexes = kV4Index;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        DefiBorrowersPage* page = start_live(screen, 200);
        QComboBox* spoke = nullptr;
        for (QComboBox* combo : page->findChildren<QComboBox*>())
            if (combo->accessibleName() == "Aave v4 spoke")
                spoke = combo;
        QVERIFY(spoke);
        QTRY_VERIFY(spoke->findText("Bluechip") > 0);
        spoke->setCurrentIndex(spoke->findText("Bluechip"));
        click(by_text(page, "LOAD"));
        QTRY_VERIFY(server_->requests.last().contains("&market=0x973a023a77420ba610f06b3858ad991df6d85a08"));
        QVERIFY(server_->requests.last().contains("&live=true"));
    }

    void live_never_overlaps_and_rests_when_hidden() {
        server_->chains = kV4Chains;
        server_->indexes = kV4Index;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        server_->hold = "live=true";
        DefiBorrowersPage* page = start_live(screen, 100);
        QTRY_COMPARE(server_->held.size(), 1);
        QTest::qWait(600); // many periods: nothing more while the first is unanswered
        screen.show_tab(0);
        screen.show_tab(1);
        QTest::qWait(200);
        QCOMPARE(server_->count(kLiveAsked), 1);
        server_->hold.clear();
        server_->release();
        // A server slower than the period is left alone as long as it took.
        QTest::qWait(300);
        QCOMPARE(server_->count(kLiveAsked), 1);
        QTRY_VERIFY_WITH_TIMEOUT(server_->count(kLiveAsked) >= 3, 8000);

        screen.show_tab(0);
        QTest::qWait(300);
        int asked = server_->count(kLiveAsked);
        QTest::qWait(600);
        QCOMPARE(server_->count(kLiveAsked), asked);
        QVERIFY(!page->refresh_scheduled());
        screen.show_tab(1);
        QTRY_VERIFY(server_->count(kLiveAsked) > asked);

        screen.hide();
        QTest::qWait(300);
        asked = server_->count(kLiveAsked);
        QTest::qWait(600);
        QCOMPARE(server_->count(kLiveAsked), asked);
        screen.show();
        QTRY_VERIFY(server_->count(kLiveAsked) > asked);
    }

    void a_refresh_keeps_the_users_place() {
        server_->chains = kV4Chains;
        server_->indexes = kV4Index;
        server_->live_rows = 60;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        DefiBorrowersPage* page = start_live(screen, 150);
        QTRY_VERIFY(shown_table(page));
        QTableWidget* table = shown_table(page);
        table->sortItems(0, Qt::DescendingOrder);
        table->selectRow(3);
        const QString user = table->item(3, 0)->text();
        QVERIFY(table->verticalScrollBar()->maximum() > 0);
        table->verticalScrollBar()->setValue(table->verticalScrollBar()->maximum() / 2);
        const int scrolled = table->verticalScrollBar()->value();
        const int asked = server_->count(kLiveAsked);
        QTRY_VERIFY(server_->count(kLiveAsked) >= asked + 3);
        QCOMPARE(table->verticalScrollBar()->value(), scrolled);
        const auto rows = table->selectionModel()->selectedRows();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(table->item(rows.first().row(), 0)->text(), user);
        QCOMPARE(table->horizontalHeader()->sortIndicatorSection(), 0);
        QCOMPARE(table->horizontalHeader()->sortIndicatorOrder(), Qt::DescendingOrder);
        QVERIFY(screen.wallet_tab()->isHidden()); // reselecting is not clicking
    }

    void live_stops_on_an_error_and_on_a_protocol_change() {
        server_->chains = kV4Chains;
        server_->indexes = kV4Index;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        DefiBorrowersPage* page = start_live(screen, 100);
        QTRY_VERIFY(shown_table(page));
        server_->unavailable = "live=true";
        server_->unavailable_msg = "node down";
        QTRY_VERIFY(says(page, "Live stopped"));
        QVERIFY(says(page, "node down"));
        auto* live = by_text<QCheckBox>(page, "Live");
        QVERIFY(!live->isChecked());
        QVERIFY(shown_table(page)); // the last rows stay
        int asked = server_->count(kLiveAsked);
        QTest::qWait(500);
        QCOMPARE(server_->count(kLiveAsked), asked);

        server_->unavailable.clear();
        click(live);
        QTRY_VERIFY(server_->count(kLiveAsked) >= asked + 2);
        page->set_protocol("aave-v3");
        QVERIFY(!live->isChecked());
        asked = server_->count(kLiveAsked);
        QTest::qWait(500);
        QCOMPARE(server_->count(kLiveAsked), asked);
        QVERIFY(!says(page, "Audit"));
    }

    void a_live_snapshot_is_a_job_first() {
        server_->chains = kV4Chains;
        server_->indexes = kV4Index;
        server_->jobs = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        DefiBorrowersPage* page = start_live(screen, 100);
        QTRY_VERIFY(by_text(page, "CANCEL"));
        QCOMPARE(server_->count(kLiveAsked), 1);
        server_->job_done = true;
        QTRY_VERIFY_WITH_TIMEOUT(shown_table(page), 8000);
        QTRY_VERIFY(server_->count(kLiveAsked) >= 3);
        QVERIFY(by_text<QCheckBox>(page, "Live")->isChecked());
    }

    void a_long_first_build_is_asked_about_with_live_too() {
        server_->chains = kV4Chains;
        server_->indexes = R"({"indexes":[]})";
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        DefiBorrowersPage* page = start_live(screen, 100);
        QTRY_VERIFY(by_text(page, "BUILD INDEX AND LOAD"));
        QTest::qWait(400);
        QCOMPARE(server_->count(kLiveAsked), 0);
        click(by_text(page, "BUILD INDEX AND LOAD"));
        QTRY_VERIFY(server_->count(kLiveAsked) >= 2);
    }

    void a_server_without_a_live_view_is_not_called_live() {
        server_->old_server = true;
        DefiScreen screen([this]() { return DefiServerConfig{server_->base(), {}, {}}; }, nullptr);
        screen.resize(1400, 900);
        screen.show();
        screen.show_tab(1);
        screen.lending_tab()->show_page(DefiLendingTab::PageCount);
        DefiBorrowersPage* page = screen.lending_tab()->borrowers_page();
        page->set_live_interval(100);
        QComboBox* protocol = page->findChildren<QComboBox*>().first();
        QCOMPARE(protocol->findData("aave-v4"), -1); // not listed by this server
        click(by_text<QCheckBox>(page, "Live"));
        QTRY_VERIFY(shown_table(page));
        QVERIFY(says(page, "no live view"));
        QVERIFY(!says(page, "Live ·"));
        QVERIFY(!by_text<QCheckBox>(page, "Live")->isChecked());
        QTest::qWait(500);
        QCOMPARE(server_->count("GET /defi/v1/1/lending/aave-v3/borrowers?"), 1);
    }

    void server_dialog_saves_and_removes() {
        // The app's constructor: URL and token come from settings and secure storage.
        fincept::SettingsRepository::instance().set("defi/server_url", "http://127.0.0.1:1");
        DefiScreen screen(nullptr);
        screen.resize(1200, 800);
        screen.show();

        // Cancel stores nothing.
        with_dialog(screen, [this](QDialog* d) {
            fields(d).first->setText(server_->base());
            fields(d).second->setText("secret-token");
            click(d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel));
        });
        QVERIFY(g_secrets.isEmpty());

        // A URL that is not one keeps the dialog open and stores nothing.
        with_dialog(screen, [this](QDialog* d) {
            fields(d).first->setText("127.0.0.1:8090");
            fields(d).second->setText("secret-token");
            click(d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save));
            QVERIFY(d->isVisible());
            click(d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel));
        });
        QVERIFY(g_secrets.isEmpty());

        const auto save = [](QDialog* d) { click(d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)); };
        with_dialog(screen, [this, save](QDialog* d) {
            fields(d).first->setText(server_->base());
            fields(d).second->setText("secret-token");
            save(d);
        });
        QCOMPARE(fincept::SettingsRepository::instance().get("defi/server_url").value(), server_->base());
        QCOMPARE(g_secrets.value("defi_server_token"), QString("secret-token"));
        QVERIFY(by_text<QLabel>(&screen, server_->base()));
        QTRY_VERIFY(server_->count("GET /defi/v1/chains ") >= 1);
        QVERIFY(server_->requests.last().toLower().contains("authorization: bearer secret-token"));

        // Opened again: the token is never read back into the field; saving it empty keeps it.
        with_dialog(screen, [this, save](QDialog* d) {
            QCOMPARE(fields(d).first->text(), server_->base());
            QVERIFY(fields(d).second->text().isEmpty());
            QVERIFY(d->findChild<QCheckBox*>()->isVisible());
            save(d);
        });
        QCOMPARE(g_secrets.value("defi_server_token"), QString("secret-token"));

        QTRY_COMPARE(server_->count("GET /defi/v1/chains "), 2); // the save above has asked, with the token
        server_->requests.clear();
        with_dialog(screen, [save](QDialog* d) {
            auto* remove = d->findChild<QCheckBox*>();
            // On the indicator: the row is wider than what of it takes a click.
            QTest::mouseClick(remove, Qt::LeftButton, {}, QPoint(8, remove->height() / 2));
            QVERIFY(remove->isChecked());
            save(d);
        });
        QVERIFY(g_secrets.isEmpty());
        QTRY_VERIFY(server_->count("GET /defi/v1/chains ") >= 1);
        QVERIFY(!server_->requests.last().toLower().contains("authorization"));
    }

  private:
    /// (URL field, token field)
    static QPair<QLineEdit*, QLineEdit*> fields(QDialog* d) {
        QPair<QLineEdit*, QLineEdit*> out;
        const auto edits = d->findChildren<QLineEdit*>();
        for (QLineEdit* e : edits)
            (e->echoMode() == QLineEdit::Password ? out.second : out.first) = e;
        return out;
    }

    /// Clicks SERVER… and runs `act` inside the modal dialog's event loop.
    static void with_dialog(DefiScreen& screen, const std::function<void(QDialog*)>& act) {
        bool seen = false;
        QTimer::singleShot(100, &screen, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            seen = true;
            act(dialog);
            if (dialog->isVisible())
                dialog->reject(); // never leave the test stuck in exec()
        });
        click(by_text(&screen, QString::fromUtf8("SERVER…")));
        QVERIFY(seen);
    }

    std::unique_ptr<FakeServer> server_;
};

QTEST_MAIN(TstDefiScreen)
#include "tst_defi_screen.moc"
