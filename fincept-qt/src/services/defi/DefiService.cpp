// src/services/defi/DefiService.cpp
#include "services/defi/DefiService.h"

#include <QTimer>
#include <QUrl>

#include <utility>

namespace fincept::services::defi {

DefiService::DefiService(ConfigProvider config, QObject* parent) : QObject(parent), config_(std::move(config)) {}

void DefiService::cancel(Slot slot) {
    ++generation_[static_cast<size_t>(slot)];
}

void DefiService::get(Slot slot, const QString& path,
                      std::function<void(const QJsonObject&, const DefiError*)> handler, bool remove) {
    const size_t index = static_cast<size_t>(slot);
    const quint64 generation = ++generation_[index];
    const DefiServerConfig config = config_();

    QString base = config.base_url.trimmed();
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    const QUrl url(base, QUrl::StrictMode);
    const bool http = url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https");

    // A URL without scheme or host must never reach HttpClient: it would read a
    // leading "/" as a Fincept API path.
    QString refused = config.token_error;
    if (refused.isEmpty() && (!url.isValid() || !http || url.host().isEmpty()))
        refused = tr("The DeFi server URL must start with http:// or https://.");
    if (!refused.isEmpty()) {
        QTimer::singleShot(0, this, [this, index, generation, handler = std::move(handler), refused, base]() {
            if (generation != generation_[index])
                return;
            const DefiError error{false, 0, refused, base};
            handler({}, &error);
        });
        return;
    }

    // Empty values = send without it (HttpClient::Headers).
    // No redirects: the token and the address asked about go to the configured server only.
    HttpClient::Headers headers{{"X-API-Key", QByteArray()},
                                {"X-Session-Token", QByteArray()},
                                {HttpClient::kNoRedirects, QByteArray()},
                                {HttpClient::kErrorTextFromMsg, QByteArray()}};
    if (!config.token.isEmpty())
        headers.insert("Authorization", "Bearer " + config.token.toUtf8());

    HttpClient::JsonCallback done = [this, index, generation, base, handler = std::move(handler)](Result<QJsonDocument> result) {
            if (generation != generation_[index])
                return; // an earlier selection's reply
            if (result.is_err()) {
                DefiError error;
                error.status = HttpClient::status_from_error(result.error());
                error.message = HttpClient::message_from_error(result.error());
                error.unreachable =
                    error.status == 0 && error.message.startsWith(QLatin1String("Network error"));
                error.server_url = base;
                if (error.status >= 300 && error.status < 400)
                    error.message = tr("The DeFi server at %1 answered with a redirect, which is not followed: your "
                                       "token and the address looked up go to the configured server only. Check the "
                                       "URL under SERVER.")
                                        .arg(base);
                handler({}, &error);
                return;
            }
            handler(result.value().object(), nullptr);
        };
    if (remove)
        HttpClient::instance().del(base + path, std::move(done), this, headers);
    else
        HttpClient::instance().get_large(base + path, std::move(done), this, headers);
}

template <class T>
void DefiService::get_data(Slot slot, const QString& path, std::function<T(const QJsonValue&)> decode,
                           Callback<T> callback) {
    get(slot, path,
        [decode = std::move(decode), callback = std::move(callback)](const QJsonObject& root, const DefiError* error) {
            DefiReply<T> reply;
            QJsonValue data;
            if (error) {
                reply.error = *error;
            } else if (decode_envelope(root, &reply.envelope, &data, &reply.error.message)) {
                reply.ok = true;
                reply.data = decode(data);
            }
            callback(reply);
        });
}

void DefiService::fetch_chains(Callback<QVector<Chain>> callback) {
    get(Slot::Chains, QStringLiteral("/defi/v1/chains"),
        [callback = std::move(callback)](const QJsonObject& root, const DefiError* error) {
            DefiReply<QVector<Chain>> reply;
            if (error) {
                reply.error = *error;
            } else {
                reply.data = decode_chains(root);
                reply.ok = !reply.data.isEmpty();
                if (!reply.ok)
                    reply.error.message = tr("The server lists no chains.");
            }
            callback(reply);
        });
}

void DefiService::fetch_pools(int chain, const QString& token_a, const QString& token_b,
                              Callback<PoolList> callback) {
    get_data<PoolList>(Slot::Pools,
                       QStringLiteral("/defi/v1/%1/pools?token_a=%2&token_b=%3")
                           .arg(QString::number(chain), token_a, token_b),
                       &decode_pools, std::move(callback));
}

void DefiService::fetch_pool(int chain, const QString& id, Callback<PoolList> callback) {
    get_data<PoolList>(Slot::Pools, QStringLiteral("/defi/v1/%1/pools/%2").arg(QString::number(chain), id),
                       &decode_pools, std::move(callback));
}

void DefiService::fetch_liquidity(int chain, const QString& id, const QString& range, int bins,
                                  Callback<LiquidityMap> callback) {
    get_data<LiquidityMap>(Slot::Liquidity,
                           QStringLiteral("/defi/v1/%1/pools/%2/liquidity?range_pct=%3&bins=%4")
                               .arg(QString::number(chain), id, range, QString::number(bins)),
                           &decode_liquidity, std::move(callback));
}

void DefiService::fetch_curve_liquidity(int chain, const QString& id, const QString& token_in,
                                        const QString& token_out, Callback<LiquidityMap> callback) {
    QString path = QStringLiteral("/defi/v1/%1/pools/%2/liquidity").arg(QString::number(chain), id);
    if (!token_in.isEmpty() && !token_out.isEmpty())
        path += QStringLiteral("?token_in=%1&token_out=%2").arg(token_in, token_out);
    get_data<LiquidityMap>(Slot::Liquidity, path, &decode_liquidity, std::move(callback));
}

void DefiService::fetch_quote(int chain, const QString& id, const QString& token_in, const QString& token_out,
                              const QString& raw_amount, Callback<QuoteResult> callback) {
    QString path = QStringLiteral("/defi/v1/%1/pools/%2/quotes?token_in=%3&amounts=%4")
                       .arg(QString::number(chain), id, token_in, raw_amount);
    if (!token_out.isEmpty())
        path += QStringLiteral("&token_out=") + token_out;
    get_data<QuoteResult>(Slot::Quote, path, &decode_quotes, std::move(callback));
}

void DefiService::fetch_reserves(int chain, Callback<QVector<AaveReserve>> callback) {
    get_data<QVector<AaveReserve>>(Slot::Reserves,
                                   QStringLiteral("/defi/v1/%1/lending/aave-v3/reserves").arg(chain),
                                   &decode_reserves, std::move(callback));
}

void DefiService::fetch_spokes(int chain, Callback<QVector<fincept::services::defi::AaveSpoke>> callback) {
    get_data<QVector<fincept::services::defi::AaveSpoke>>(
        Slot::Spokes, QStringLiteral("/defi/v1/%1/lending/aave-v4/reserves").arg(chain), &decode_spokes,
        std::move(callback));
}

void DefiService::fetch_markets(int chain, int offset, Callback<MorphoMarketPage> callback) {
    get_data<MorphoMarketPage>(Slot::Markets,
                               QStringLiteral("/defi/v1/%1/lending/morpho/markets?limit=%2&offset=%3")
                                   .arg(chain)
                                   .arg(kMarketsPageSize)
                                   .arg(offset),
                               &decode_markets, std::move(callback));
}

void DefiService::fetch_vaults(int chain, int offset, Callback<MorphoVaultPage> callback) {
    get_data<MorphoVaultPage>(Slot::Vaults,
                              QStringLiteral("/defi/v1/%1/lending/morpho/vaults?limit=%2&offset=%3")
                                  .arg(chain)
                                  .arg(kVaultsPageSize)
                                  .arg(offset),
                              &decode_vaults, std::move(callback));
}

void DefiService::fetch_wallet(int chain, const QString& address, Callback<Wallet> callback) {
    get_data<Wallet>(Slot::Wallet,
                     QStringLiteral("/defi/v1/%1/wallets/%2/positions").arg(QString::number(chain), address),
                     &decode_wallet, std::move(callback));
}

void DefiService::fetch_borrowers(int chain, const BorrowerQuery& query,
                                  Callback<fincept::services::defi::Borrowers> callback) {
    QString path = QStringLiteral("/defi/v1/%1/lending/%2/borrowers?limit=%3&sort=%4")
                       .arg(QString::number(chain), query.protocol, QString::number(query.limit), query.sort);
    const std::pair<const char*, const QString&> optional[] = {{"&market=", query.market},
                                                              {"&max_hf=", query.max_hf},
                                                              {"&min_debt=", query.min_debt},
                                                              {"&min_debt_usd=", query.min_debt_usd},
                                                              {"&abandoned=", query.abandoned}};
    for (const auto& [name, value] : optional) {
        if (!value.isEmpty())
            path += QLatin1String(name) + value;
    }
    if (query.hide_bad_debt)
        path += QStringLiteral("&bad_debt=exclude");
    if (query.live)
        path += QStringLiteral("&live=true");
    get(Slot::Borrowers, path, [callback = std::move(callback)](const QJsonObject& root, const DefiError* error) {
        DefiReply<fincept::services::defi::Borrowers> reply;
        QJsonValue data;
        if (error) {
            reply.error = *error;
        } else if (decode_job_ticket(root, &reply.data.job_id)) {
            reply.ok = true;
            reply.data.pending = true;
        } else if (decode_envelope(root, &reply.envelope, &data, &reply.error.message)) {
            reply.ok = true;
            reply.data = decode_borrowers(data);
        }
        callback(reply);
    });
}

void DefiService::fetch_borrower_index(int chain, const QString& protocol,
                                       Callback<fincept::services::defi::BorrowerIndex> callback) {
    using Index = fincept::services::defi::BorrowerIndex;
    const QString name = protocol + QStringLiteral("-borrowers");
    get(Slot::Borrowers, QStringLiteral("/defi/v1/%1/indexes").arg(chain),
        [this, chain, name, callback = std::move(callback)](const QJsonObject& root, const DefiError* error) {
            DefiReply<Index> reply;
            if (error) {
                reply.error = *error;
                callback(reply);
                return;
            }
            if (!decode_borrower_index(root, name, &reply.data)) {
                reply.error.message = tr("The server did not say which indexes it has.");
                callback(reply);
                return;
            }
            if (!reply.data.exists) {
                reply.ok = true;
                callback(reply);
                return;
            }
            get(Slot::Borrowers, QStringLiteral("/defi/v1/%1/head").arg(chain),
                [index = reply.data, callback](const QJsonObject& head, const DefiError* head_error) {
                    DefiReply<Index> out;
                    out.data = index;
                    QJsonValue data;
                    if (head_error) {
                        out.error = *head_error;
                    } else if (decode_envelope(head, &out.envelope, &data, &out.error.message)) {
                        const QJsonObject o = data.toObject();
                        const QJsonObject finalized = o.value("finalized").toObject();
                        out.data.finalized_block =
                            (finalized.isEmpty() ? o : finalized).value("number").toDouble();
                        out.ok = true;
                    }
                    callback(out);
                });
        });
}

void DefiService::fetch_v4_page(int chain, const QString& token_a, const QString& token_b, int offset, int limit,
                                Callback<PoolList> callback) {
    get_data<PoolList>(Slot::MorePools,
                       QStringLiteral("/defi/v1/%1/pools?token_a=%2&token_b=%3&protocol=uniswap_v4&limit=%4&offset=%5")
                           .arg(QString::number(chain), token_a, token_b, QString::number(limit),
                                QString::number(offset)),
                       &decode_pools, std::move(callback));
}

void DefiService::fetch_history(int chain, const QString& subject, qint64 from, qint64 to, const QString& interval,
                                Callback<fincept::services::defi::History> callback) {
    const QString path = QStringLiteral("/defi/v1/%1/%2/history?from=%3&to=%4&interval=%5")
                             .arg(QString::number(chain), subject, QString::number(from), QString::number(to), interval);
    get(Slot::History, path, [callback = std::move(callback)](const QJsonObject& root, const DefiError* error) {
        DefiReply<fincept::services::defi::History> reply;
        QJsonValue data;
        if (error) {
            reply.error = *error;
        } else if (decode_job_ticket(root, &reply.data.job_id)) {
            reply.ok = true;
            reply.data.pending = true;
        } else if (decode_envelope(root, &reply.envelope, &data, &reply.error.message)) {
            reply.ok = true;
            reply.data = decode_history(data);
        }
        callback(reply);
    });
}

void DefiService::fetch_job(qint64 id, Callback<fincept::services::defi::Job> callback) {
    get(Slot::Job, QStringLiteral("/defi/v1/jobs/%1").arg(id),
        [callback = std::move(callback)](const QJsonObject& root, const DefiError* error) {
            DefiReply<fincept::services::defi::Job> reply;
            if (error) {
                reply.error = *error;
            } else {
                reply.ok = true;
                reply.data = decode_job(root);
            }
            callback(reply);
        });
}

void DefiService::cancel_job(qint64 id, std::function<void(const DefiError*)> callback) {
    get(
        Slot::JobCancel, QStringLiteral("/defi/v1/jobs/%1").arg(id),
        [callback = std::move(callback)](const QJsonObject&, const DefiError* error) { callback(error); },
        /*remove=*/true);
}

} // namespace fincept::services::defi
