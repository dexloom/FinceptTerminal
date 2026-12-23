// src/services/defi/DefiService.h
//
// Reads the DeFi data server (/defi/v1): pools, liquidity, quotes, lending
// markets and wallet positions. Read-only; a request is made only when a caller
// asks (no timers, no polling).
//
// The server is not Fincept's: every request goes out WITHOUT the user's Fincept
// API key and session token, and carries only the DeFi server's own bearer token
// when one is configured. Redirects are not followed (a 3xx is an error), and
// URLs are not logged with their path (HttpClient logs scheme://host/<redacted>
// for foreign hosts).
//
// Each view owns its own DefiService, so one panel's requests cannot cancel
// another's. A newer request on a slot supersedes the older one, whose reply is
// dropped; a callback never runs after the service is destroyed.
#pragma once
#include "network/http/HttpClient.h"
#include "services/defi/DefiDecode.h"

#include <QObject>

#include <array>
#include <functional>

namespace fincept::services::defi {

inline QString default_server_url() {
    return QStringLiteral("http://127.0.0.1:8090");
}

struct DefiServerConfig {
    QString base_url;
    QString token;       ///< optional bearer token
    QString token_error; ///< the configuration could not be read: nothing is sent
};

struct DefiError {
    bool unreachable = false; ///< no HTTP answer at all
    int status = 0;
    QString message;
    QString server_url;
};

template <class T>
struct DefiReply {
    bool ok = false;
    Envelope envelope;
    T data{};
    DefiError error;
};

class DefiService : public QObject {
    Q_OBJECT
  public:
    template <class T>
    using Callback = std::function<void(const DefiReply<T>&)>;
    using ConfigProvider = std::function<DefiServerConfig()>;

    /// What a request is for: one reply per slot is ever delivered.
    enum class Slot { Chains, Pools, Liquidity, Quote, Reserves, Markets, Vaults, Wallet, Borrowers, Job, JobCancel, History, MorePools, Spokes, Count };

    explicit DefiService(ConfigProvider config, QObject* parent = nullptr);

    static constexpr int kMarketsPageSize = 200; ///< the server's maximum
    static constexpr int kVaultsPageSize = 100;  ///< the server's maximum

    void fetch_chains(Callback<QVector<Chain>> callback);
    void fetch_pools(int chain, const QString& token_a, const QString& token_b, Callback<PoolList> callback);
    void fetch_pool(int chain, const QString& id, Callback<PoolList> callback);
    /// `range` is a percentage ("5", "20", "50") or "full".
    void fetch_liquidity(int chain, const QString& id, const QString& range, int bins,
                         Callback<LiquidityMap> callback);
    /// Curve: composition and the slippage ladder from `token_in` to `token_out` (both
    /// empty = the server's first two coins). Same slot as fetch_liquidity().
    void fetch_curve_liquidity(int chain, const QString& id, const QString& token_in, const QString& token_out,
                               Callback<LiquidityMap> callback);
    /// `token_out` may be empty for a pool of two coins.
    void fetch_quote(int chain, const QString& id, const QString& token_in, const QString& token_out,
                     const QString& raw_amount, Callback<QuoteResult> callback);
    void fetch_reserves(int chain, Callback<QVector<AaveReserve>> callback);
    /// Aave v4's spokes.
    void fetch_spokes(int chain, Callback<QVector<fincept::services::defi::AaveSpoke>> callback);
    void fetch_markets(int chain, int offset, Callback<MorphoMarketPage> callback);
    void fetch_vaults(int chain, int offset, Callback<MorphoVaultPage> callback);
    void fetch_wallet(int chain, const QString& address, Callback<Wallet> callback);

    struct BorrowerQuery {
        QString protocol; ///< "aave-v3", "aave-v4" or "morpho"
        QString market;   ///< Morpho: a market id; Aave v4: a spoke's address; empty = all
        QString max_hf;   ///< empty = any
        QString sort = QStringLiteral("hf"); ///< "hf", "debt" (one market or Aave) or "debt_usd" (across markets)
        QString min_debt;     ///< in the debt's own unit; empty = the server's default
        QString min_debt_usd; ///< across Morpho markets, instead of min_debt
        QString abandoned;    ///< Morpho: "include" or "exclude"; empty = the server's default
        bool hide_bad_debt = false;
        bool live = false; ///< positions brought to the head; a server without it ignores this
        int limit = 100;
    };
    /// The reply's data is either the ranking or the job building it (data.pending).
    void fetch_borrowers(int chain, const BorrowerQuery& query, Callback<fincept::services::defi::Borrowers> callback);
    /// Whether the ranking can be read without starting a scan: /indexes, then /head if something
    /// is built. Shares the Borrowers slot, so a newer question drops it.
    void fetch_borrower_index(int chain, const QString& protocol, Callback<fincept::services::defi::BorrowerIndex> callback);
    /// The next page of the pair's v4 pools (the other protocols are not asked again).
    void fetch_v4_page(int chain, const QString& token_a, const QString& token_b, int offset, int limit,
                       Callback<PoolList> callback);
    /// `subject` is "pools/{id}", "lending/aave-v3/reserves/{asset}" or "lending/morpho/markets/{id}".
    /// The reply's data is either the history or the job collecting it (data.pending).
    void fetch_history(int chain, const QString& subject, qint64 from, qint64 to, const QString& interval,
                       Callback<fincept::services::defi::History> callback);
    void fetch_job(qint64 id, Callback<fincept::services::defi::Job> callback);
    /// DELETE the job. Needs a token with the write role: 401/403 otherwise.
    void cancel_job(qint64 id, std::function<void(const DefiError* error)> callback);

    /// The selection changed: whatever is in flight on `slot` is no longer wanted.
    void cancel(Slot slot);

  private:
    /// GET `path` (under the server URL) and hand the body to `handler`, unless a
    /// newer request or a cancel() has superseded it.
    void get(Slot slot, const QString& path,
             std::function<void(const QJsonObject& root, const DefiError* error)> handler,
             bool remove = false);
    /// get() plus the envelope: `decode` reads "data".
    template <class T>
    void get_data(Slot slot, const QString& path, std::function<T(const QJsonValue&)> decode, Callback<T> callback);

    ConfigProvider config_;
    std::array<quint64, static_cast<size_t>(Slot::Count)> generation_{};
};

} // namespace fincept::services::defi
