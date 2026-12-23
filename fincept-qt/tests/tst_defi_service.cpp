// tst_defi_service — src/services/defi/DefiService.{h,cpp} over the real
// HttpClient against a loopback server:
//   * the user's Fincept API key and session token never reach the DeFi server,
//     even when it shares a host with the Fincept API; its own token does,
//     as a bearer token;
//   * a reply for an earlier selection, or a cancelled one, is dropped;
//   * HTTP errors carry the server's "msg"; no answer is "unreachable";
//   * a URL without scheme is refused and nothing is sent.
#include "network/http/HttpClient.h"

#include "core/telemetry/ClientInfo.h"
#include "core/telemetry/UsageReporter.h"
#include "services/defi/DefiService.h"

#include <QNetworkRequest>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

// ── Stubs for the app's telemetry (only reached for Fincept API URLs / failures) ──
namespace fincept::telemetry {
void ClientInfo::apply_headers(QNetworkRequest&) {}
void UsageReporter::note_http_error(const QUrl&, int, int, const QString&) {}
} // namespace fincept::telemetry

using fincept::HttpClient;
using namespace fincept::services::defi;

namespace {

/// Records every request; answers when told to, so replies can be reordered.
class HeldServer : public QObject {
  public:
    bool start() {
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = server_.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                    const QByteArray request = s->readAll();
                    if (!request.contains("\r\n\r\n"))
                        return;
                    requests << request;
                    sockets << s;
                    if (!answer_with.isEmpty())
                        answer(static_cast<int>(sockets.size()) - 1, status, answer_with);
                });
            }
        });
        return server_.listen(QHostAddress::LocalHost, 0);
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()); }
    void answer(int index, int code, const QByteArray& body) {
        QTcpSocket* s = sockets.at(index);
        s->write("HTTP/1.1 " + QByteArray::number(code) + " X\r\n" + extra_headers +
                 "Content-Type: application/json\r\nContent-Length: " +
                 QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        s->disconnectFromHost();
    }

    QList<QByteArray> requests;
    QList<QTcpSocket*> sockets;
    QByteArray answer_with; ///< non-empty: answer at once
    int status = 200;
    QByteArray extra_headers; ///< whole "Name: value\r\n" lines

  private:
    QTcpServer server_;
};

QByteArray pools_body(const char* id) {
    return QByteArray(R"({"chain":1,"block":5,"age_s":1,"cached":false,"data":{"protocol":"uniswap_v3","id":")") + id +
           R"("}})";
}

} // namespace

class TstDefiService : public QObject {
    Q_OBJECT
  private slots:
    void init() {
        server_ = std::make_unique<HeldServer>();
        QVERIFY(server_->start());
        // The worst case: the DeFi server's host is also the Fincept API host,
        // so HttpClient would attach the credentials by default.
        HttpClient::instance().set_base_url(server_->base());
        HttpClient::instance().set_auth_header("fincept-secret-key");
        HttpClient::instance().set_session_token("fincept-secret-session");
    }

    void no_fincept_credentials_are_sent() {
        QString token;
        DefiService service([&]() { return DefiServerConfig{server_->base() + "/", token, {}}; });
        server_->answer_with = pools_body("0x1");
        int done = 0;
        service.fetch_chains([&](const DefiReply<QVector<Chain>>&) { ++done; });
        service.fetch_pools(1, "0xa", "0xb", [&](const DefiReply<PoolList>&) { ++done; });
        service.fetch_pool(1, "0x1", [&](const DefiReply<PoolList>&) { ++done; });
        service.fetch_liquidity(1, "0x1", "20", 80, [&](const DefiReply<LiquidityMap>&) { ++done; });
        service.fetch_curve_liquidity(1, "0x1", "0xa", "0xb", [&](const DefiReply<LiquidityMap>&) { ++done; });
        service.fetch_quote(1, "0x1", "0xa", "0xb", "5", [&](const DefiReply<QuoteResult>&) { ++done; });
        service.fetch_reserves(1, [&](const DefiReply<QVector<AaveReserve>>&) { ++done; });
        service.fetch_markets(1, 0, [&](const DefiReply<MorphoMarketPage>&) { ++done; });
        service.fetch_vaults(1, 0, [&](const DefiReply<MorphoVaultPage>&) { ++done; });
        service.fetch_wallet(1, "0xc", [&](const DefiReply<Wallet>&) { ++done; });
        // Superseded requests are still sent, so every one is inspected.
        DefiService::BorrowerQuery morpho;
        morpho.protocol = "morpho";
        morpho.market = "0xm";
        morpho.max_hf = "1.1";
        morpho.sort = "debt";
        morpho.min_debt = "0";
        morpho.hide_bad_debt = true;
        service.fetch_borrowers(1, morpho, [&](const DefiReply<Borrowers>&) { ++done; });
        service.fetch_v4_page(1, "0xa", "0xb", 20, 20, [&](const DefiReply<PoolList>&) { ++done; });
        service.fetch_history(1, "pools/0x1", 10, 20, "1h", [&](const DefiReply<History>&) { ++done; });
        service.fetch_job(7, [&](const DefiReply<Job>&) { ++done; });
        service.cancel_job(7, [&](const DefiError*) { ++done; });
        QTRY_COMPARE(server_->requests.size(), 15);
        for (const QByteArray& request : std::as_const(server_->requests)) {
            const QByteArray lower = request.toLower();
            QVERIFY2(!lower.contains("x-api-key"), request.constData());
            QVERIFY2(!lower.contains("x-session-token"), request.constData());
            QVERIFY(!request.contains("fincept-secret"));
            QVERIFY(!lower.contains("authorization"));
        }

        token = "defi-token";
        service.fetch_pool(1, "0x1", [](const DefiReply<PoolList>&) {});
        QTRY_COMPARE(server_->requests.size(), 16);
        const QByteArray sent = server_->requests.last();
        QVERIFY2(sent.toLower().contains("authorization: bearer defi-token"), sent.constData()); // header names are case-insensitive
        QVERIFY(!sent.contains("fincept-secret"));
        QVERIFY(sent.startsWith("GET /defi/v1/1/pools/0x1 "));
    }

    void replies_for_an_earlier_selection_are_dropped() {
        DefiService service([&]() { return DefiServerConfig{server_->base(), {}, {}}; });
        QStringList delivered;
        const auto record = [&](const DefiReply<PoolList>& r) {
            delivered << (r.ok ? r.data.pools.value(0).id : r.error.message);
        };
        service.fetch_pool(1, "first", record);
        QTRY_COMPARE(server_->requests.size(), 1);
        service.fetch_pool(1, "second", record);
        QTRY_COMPARE(server_->requests.size(), 2);
        // The newer answer first, the stale one after it.
        server_->answer(1, 200, pools_body("second"));
        server_->answer(0, 200, pools_body("first"));
        QTRY_COMPARE(delivered.size(), 1);
        QTest::qWait(200);
        QCOMPARE(delivered, QStringList({"second"}));

        service.fetch_pool(1, "third", record);
        QTRY_COMPARE(server_->requests.size(), 3);
        service.cancel(DefiService::Slot::Pools);
        server_->answer(2, 200, pools_body("third"));
        QTest::qWait(200);
        QCOMPARE(delivered, QStringList({"second"}));
    }

    void server_errors_and_unreachable() {
        QString base = server_->base();
        DefiService service([&]() { return DefiServerConfig{base, {}, {}}; });
        server_->status = 404;
        server_->answer_with = R"({"code":404,"error":"not_found","msg":"no Morpho market has this id"})";
        DefiReply<PoolList> reply;
        int done = 0;
        const auto keep = [&](const DefiReply<PoolList>& r) {
            reply = r;
            ++done;
        };
        service.fetch_pool(1, "x", keep);
        QTRY_COMPARE(done, 1);
        QVERIFY(!reply.ok && !reply.error.unreachable);
        QCOMPARE(reply.error.status, 404);
        QCOMPARE(reply.error.message, QString("no Morpho market has this id"));

        QTcpServer closed;
        QVERIFY(closed.listen(QHostAddress::LocalHost, 0));
        base = QStringLiteral("http://127.0.0.1:%1").arg(closed.serverPort());
        closed.close();
        service.fetch_pool(1, "x", keep);
        QTRY_COMPARE(done, 2);
        QVERIFY(reply.error.unreachable);
        QCOMPARE(reply.error.server_url, base);
    }

    void rankings_jobs_and_cancel() {
        DefiService service([&]() { return DefiServerConfig{server_->base(), "t", {}}; });
        server_->status = 202;
        server_->answer_with = R"({"job_id":7,"status":"/defi/v1/jobs/7"})";
        DefiReply<Borrowers> ranking;
        int done = 0;
        DefiService::BorrowerQuery aave;
        aave.protocol = "aave-v3";
        aave.max_hf = "1.1";
        service.fetch_borrowers(1, aave, [&](const DefiReply<Borrowers>& r) {
            ranking = r;
            ++done;
        });
        QTRY_COMPARE(done, 1);
        QVERIFY(ranking.ok && ranking.data.pending);
        QCOMPARE(ranking.data.job_id, 7);
        QVERIFY(server_->requests.last().startsWith(
            "GET /defi/v1/1/lending/aave-v3/borrowers?limit=100&sort=hf&max_hf=1.1 "));

        server_->status = 403;
        server_->answer_with = R"({"code":403,"error":"forbidden","msg":"write role required"})";
        int status = 0;
        service.cancel_job(7, [&](const DefiError* e) { status = e ? e->status : -1; });
        QTRY_COMPARE(status, 403);
        QVERIFY(server_->requests.last().startsWith("DELETE /defi/v1/jobs/7 "));
    }

    void live_and_aave_v4_parameters() {
        DefiService service([&]() { return DefiServerConfig{server_->base(), {}, {}}; });
        server_->answer_with = R"({"chain":1,"block":5,"data":{"spokes":[{"spoke":"0xs","name":"Main"}]}})";
        QVector<AaveSpoke> spokes;
        service.fetch_spokes(1, [&](const DefiReply<QVector<AaveSpoke>>& r) { spokes = r.data; });
        QTRY_COMPARE(spokes.size(), 1);
        QVERIFY(server_->requests.last().startsWith("GET /defi/v1/1/lending/aave-v4/reserves "));

        DefiService::BorrowerQuery query;
        query.protocol = "aave-v4";
        query.market = "0xs";
        query.live = true;
        server_->answer_with = R"({"chain":1,"block":5,"data":{"protocol":"aave-v4","borrowers":[]}})";
        int done = 0;
        service.fetch_borrowers(1, query, [&](const DefiReply<Borrowers>&) { ++done; });
        QTRY_COMPARE(done, 1);
        QVERIFY(server_->requests.last().startsWith(
            "GET /defi/v1/1/lending/aave-v4/borrowers?limit=100&sort=hf&market=0xs&live=true "));
        query.live = false;
        service.fetch_borrowers(1, query, [&](const DefiReply<Borrowers>&) { ++done; });
        QTRY_COMPARE(done, 2);
        QVERIFY(!server_->requests.last().contains("live=")); // "keep-alive" is in the headers
    }

    void redirects_are_not_followed_data() {
        QTest::addColumn<int>("code");
        for (int code : {301, 302, 303, 307, 308})
            QTest::newRow(QByteArray::number(code).constData()) << code;
    }

    void redirects_are_not_followed() {
        QFETCH(int, code);
        HeldServer elsewhere;
        QVERIFY(elsewhere.start());
        elsewhere.answer_with = pools_body("elsewhere");
        server_->status = code;
        server_->extra_headers = "Location: " + elsewhere.base().toUtf8() + "/defi/v1/1/wallets/0xabc/positions\r\n";
        server_->answer_with = "{}";
        DefiService service([&]() { return DefiServerConfig{server_->base(), "defi-token", {}}; });
        DefiReply<Wallet> reply;
        int done = 0;
        service.fetch_wallet(1, "0xabc", [&](const DefiReply<Wallet>& r) {
            reply = r;
            ++done;
        });
        QTRY_COMPARE(done, 1);
        int cancel_status = 0;
        service.cancel_job(7, [&](const DefiError* e) { cancel_status = e ? e->status : -1; });
        QTRY_VERIFY(cancel_status != 0);
        QTest::qWait(200);
        QVERIFY2(elsewhere.requests.isEmpty(), elsewhere.requests.value(0).constData());
        QVERIFY(!reply.ok);
        QCOMPARE(reply.error.status, code);
        QVERIFY2(reply.error.message.contains("redirect"), qPrintable(reply.error.message));
        QCOMPARE(cancel_status, code); // a redirected DELETE is not a success
    }

    // What every other caller of HttpClient gets is as before: "error" is read, "msg" is not,
    // and redirects are followed.
    void other_requests_are_unchanged() {
        const QByteArray body = R"({"code":400,"error":"machine_code","msg":"a sentence"})";
        server_->status = 400;
        server_->answer_with = body;
        QStringList messages;
        const auto keep = [&](fincept::Result<QJsonDocument> r) {
            messages << (r.is_err() ? HttpClient::message_from_error(r.error()) : QStringLiteral("ok"));
        };
        HttpClient::instance().get(server_->base() + "/a", keep, this);
        QTRY_COMPARE(messages.size(), 1);
        HttpClient::instance().get(server_->base() + "/b", keep, this, {{HttpClient::kErrorTextFromMsg, {}}});
        QTRY_COMPARE(messages.size(), 2);
        QCOMPARE(messages, QStringList({"machine_code", "a sentence"}));
        QCOMPARE(HttpClient::error_text_from_body(QJsonDocument::fromJson(body).object()), QString("machine_code"));
        QVERIFY(!server_->requests.last().toLower().contains("fincept-option"));

        HeldServer elsewhere;
        QVERIFY(elsewhere.start());
        elsewhere.answer_with = "{}";
        server_->status = 302;
        server_->extra_headers = "Location: " + elsewhere.base().toUtf8() + "/c\r\n";
        HttpClient::instance().get(server_->base() + "/c", keep, this);
        QTRY_COMPARE(messages.size(), 3);
        QCOMPARE(messages.last(), QString("ok"));
        QCOMPARE(elsewhere.requests.size(), 1);
    }

    void bad_configuration_sends_nothing() {
        DefiServerConfig config{"127.0.0.1:8090", {}, {}};
        DefiService service([&]() { return config; });
        QStringList errors;
        const auto keep = [&](const DefiReply<PoolList>& r) { errors << r.error.message; };
        service.fetch_pool(1, "x", keep);
        QTRY_COMPARE(errors.size(), 1);
        config = {server_->base(), {}, "The stored DeFi server token could not be read."};
        service.fetch_pool(1, "x", keep);
        QTRY_COMPARE(errors.size(), 2);
        QVERIFY(errors.at(1).contains("could not be read"));
        QCOMPARE(server_->requests.size(), 0);
    }

    void no_callback_after_the_service_is_gone() {
        int done = 0;
        auto service = std::make_unique<DefiService>([&]() { return DefiServerConfig{server_->base(), {}, {}}; });
        service->fetch_pool(1, "x", [&](const DefiReply<PoolList>&) { ++done; });
        QTRY_COMPARE(server_->requests.size(), 1);
        service.reset();
        server_->answer(0, 200, pools_body("x"));
        QTest::qWait(200);
        QCOMPARE(done, 0);
    }

  private:
    std::unique_ptr<HeldServer> server_;
};

QTEST_GUILESS_MAIN(TstDefiService)
#include "tst_defi_service.moc"
