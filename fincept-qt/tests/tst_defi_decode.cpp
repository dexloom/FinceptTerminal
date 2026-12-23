// tst_defi_decode — src/services/defi/DefiDecode.{h,cpp} (pure, Qt Core) on
// trimmed copies of real DeFi data server answers (data/defi/):
//   Uniswap v2 / v3 / v4 and Curve pools, v3 and Curve liquidity, quotes, Aave
//   reserves, Morpho markets and vaults, wallets (a failed protocol next to a
//   good one), error bodies; nulls stay unknown; unknown protocols and models
//   are reported as unsupported; the price direction and the amount → raw
//   conversion are exact for 18 decimals.
#include "services/defi/DefiDecode.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

#include <cmath>

using namespace fincept::services::defi;

namespace {

QJsonObject fixture(const char* name) {
    QFile file(QStringLiteral(FINCEPT_SOURCE_DIR "/tests/data/defi/%1.json").arg(QLatin1String(name)));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonValue data_of(const char* name) {
    Envelope envelope;
    QJsonValue data;
    QString error;
    return decode_envelope(fixture(name), &envelope, &data, &error) ? data : QJsonValue();
}

} // namespace

class TstDefiDecode : public QObject {
    Q_OBJECT
  private slots:
    void envelope_carries_block_age_and_cache() {
        Envelope envelope;
        QJsonValue data;
        QString error;
        QVERIFY(decode_envelope(fixture("pools_v2_v3"), &envelope, &data, &error));
        QCOMPARE(envelope.chain, 1);
        QCOMPARE(envelope.block, 26685429);
        QVERIFY(envelope.age_s.has_value());
        QCOMPARE(*envelope.age_s, 17);
        QVERIFY(!envelope.cached);
    }

    void error_bodies() {
        const QJsonObject body = fixture("err_badpool");
        int code = 0;
        QVERIFY(decode_error_body(body, &code).startsWith("bad request: 0xA0b8"));
        QCOMPARE(code, 400);
        Envelope envelope;
        QJsonValue data;
        QString error;
        QVERIFY(!decode_envelope(body, &envelope, &data, &error));
        QVERIFY(error.startsWith("bad request"));
        QCOMPARE(decode_error_body(QJsonObject{{"error", "not_found"}}), QString("not_found"));
    }

    void uniswap_pools() {
        const PoolList list = decode_pools(data_of("pools_v2_v3"));
        QCOMPARE(list.pools.size(), 2);
        const Pool& v2 = list.pools.at(0);
        QCOMPARE(v2.protocol, QString("uniswap_v2"));
        QVERIFY(v2.liquidity.isEmpty());
        QCOMPARE(v2.reserve1.raw, QString("5339598937047178320344")); // the string, not a double
        QVERIFY(pool_depth(v2).has_value());
        const Pool& v3 = list.pools.at(1);
        QCOMPARE(v3.tokens.size(), 2);
        QCOMPARE(v3.tokens.at(1).symbol, QString("WETH"));
        QCOMPARE(*v3.fee_pips, 100);
        QCOMPARE(v3.liquidity, QString("40646932802365900"));
        QVERIFY(!pool_is_empty(v3));
        QVERIFY(!list.v4_complete);
        QVERIFY(!list.v4_note.isEmpty());
    }

    void v4_nulls_stay_unknown_and_empty_pools_sort_last() {
        PoolList list = decode_pools(data_of("pools_v4"));
        QCOMPARE(list.pools.size(), 2);
        QVERIFY(!list.pools.at(0).balances.at(0).amount.has_value()); // null, not 0
        QCOMPARE(list.pools.at(0).tokens.at(0).address, QString("0x0000000000000000000000000000000000000000"));
        QCOMPARE(list.pools.at(0).id.size(), 66);
        QVERIFY(pool_is_empty(list.pools.at(1)));
        std::swap(list.pools[0], list.pools[1]);
        sort_pools(list.pools);
        QVERIFY(!pool_is_empty(list.pools.first()));
        QVERIFY(pool_is_empty(list.pools.last()));
    }

    void merged_list_with_curve() {
        const PoolList list = decode_pools(data_of("pools_merged"));
        QCOMPARE(list.pools.size(), 4);
        QCOMPARE(*list.curve_total, 52);
        const Pool& curve = list.pools.last();
        QCOMPARE(curve.protocol, QString("curve"));
        QVERIFY(protocol_supported(curve.protocol));
        QCOMPARE(curve.tokens.size(), 3);
        QCOMPARE(curve.balances.size(), 3);
        QVERIFY(curve.balances.at(1).amount.has_value());
        QVERIFY(!curve.price.has_value());
        QVERIFY(!pool_depth(curve).has_value());
        QVERIFY(!pool_is_empty(curve));
        QVERIFY(curve.fee_pct.has_value());
        QVERIFY(curve.pair_index0 && curve.pair_index1);
    }

    void curve_underlying_coins() {
        const PoolList list = decode_pools(data_of("pools_curve"));
        QCOMPARE(list.pools.size(), 2);
        QVERIFY(!list.pools.at(0).pair_underlying);
        QVERIFY(list.pools.at(1).pair_underlying);
        QVERIFY(!list.pools.at(1).underlying.isEmpty());
    }

    void protocol_failures_are_reported() {
        const PoolList list = decode_pools(QJsonObject{
            {"pools", QJsonArray()},
            {"errors", QJsonArray{QJsonObject{{"protocol", "curve"}, {"msg", "node timeout"}}, "v4 failed"}}});
        QCOMPARE(list.errors, QStringList({"curve: node timeout", "v4 failed"}));
    }

    void unknown_protocol_and_model() {
        const Pool pool = decode_pool(QJsonObject{{"protocol", "balancer"}, {"id", "0x1"}, {"price", QJsonValue()}});
        QVERIFY(!protocol_supported(pool.protocol));
        QVERIFY(!pool_is_empty(pool));
        QVERIFY(!pool_depth(pool).has_value());
        const LiquidityMap map = decode_liquidity(
            QJsonObject{{"model", "bins_v9"}, {"bins", QJsonArray{QJsonObject{{"price_lower", 1}, {"price_upper", 2}}}}});
        QVERIFY(!liquidity_model_supported(map.model));
        QVERIFY(map.bins.isEmpty());
    }

    void v3_liquidity() {
        const LiquidityMap map = decode_liquidity(data_of("liquidity_v3"));
        QCOMPARE(map.model, QString("ticks"));
        QCOMPARE(map.bins.size(), 6);
        QCOMPARE(map.bins.first().amount1.raw, QString("397054079095622334852"));
        QCOMPARE(*map.range_pct, 20.0);
        QCOMPARE(map.depth.size(), 2);
        QCOMPARE(map.depth.at(0).pct, 2.0);
    }

    void curve_liquidity() {
        const LiquidityMap map = decode_liquidity(data_of("liquidity_curve"));
        QCOMPARE(map.model, QString("curve_composition"));
        QVERIFY(liquidity_model_supported(map.model));
        QCOMPARE(map.composition.size(), 3);
        QCOMPARE(map.composition.at(2).symbol, QString("USDT"));
        QVERIFY(*map.composition.at(2).share_pct > 69);
        QCOMPARE(map.slippage.quotes.size(), map.slippage.sizes_pct.size());
        QVERIFY(map.slippage.quotes.size() > 5);
        QCOMPARE(map.slippage.token_in.symbol, QString("DAI"));
    }

    void quotes() {
        const QuoteResult v3 = decode_quotes(data_of("quotes_v3"));
        QCOMPARE(v3.quotes.size(), 2);
        QCOMPARE(v3.quotes.at(0).amount_out.raw, QString("677881770478613315"));
        QCOMPARE(raw_to_amount(v3.quotes.at(0).amount_out.raw, 18), QString("0.677881770478613315"));
        QVERIFY(v3.quotes.at(0).error.isEmpty());
        const QuoteResult curve = decode_quotes(data_of("quotes_curve"));
        QCOMPARE(*curve.fee_pct, 0.015);
        QVERIFY(*curve.quotes.at(0).price_impact_pct < 0);
        // A dynamic-fee pool sends neither a fee nor, sometimes, an impact.
        const QuoteResult dynamic = decode_quotes(QJsonObject{
            {"quotes", QJsonArray{QJsonObject{{"fee", QJsonValue()}, {"price_impact_pct", QJsonValue()}}}}});
        QVERIFY(dynamic.quotes.at(0).fee.raw.isEmpty());
        QVERIFY(!dynamic.quotes.at(0).price_impact_pct.has_value());
    }

    void reserves_markets_vaults() {
        const auto reserves = decode_reserves(data_of("reserves"));
        QCOMPARE(reserves.size(), 2);
        QCOMPARE(reserves.at(0).symbol, QString("WETH"));
        QCOMPARE(*reserves.at(0).ltv_bps, 8100.0);
        QVERIFY(reserves.at(0).flags.isEmpty());
        QCOMPARE(reserves.at(1).flags, QStringList({"no_borrowing"}));
        const MorphoMarketPage markets = decode_markets(data_of("markets"));
        QCOMPARE(markets.total, 365);
        QCOMPARE(markets.markets.size(), 2);
        QCOMPARE(markets.markets.at(0).collateral_symbol, QString("cbBTC"));
        QVERIFY(markets.markets.at(0).supplied.usd.has_value());
        const MorphoVaultPage vaults = decode_vaults(data_of("vaults"));
        QCOMPARE(vaults.total, 170);
        QCOMPARE(vaults.vaults.at(0).asset_symbol, QString("RLUSD"));
    }

    void wallet() {
        const Wallet w = decode_wallet(data_of("wallet"));
        QCOMPARE(w.sections.size(), 2);
        QVERIFY(w.sections.at(0).aave.has_value());
        QVERIFY(!w.sections.at(0).aave->health_factor.has_value()); // null: no debt, not zero
        QVERIFY(!w.sections.at(0).aave->has_debt);
        const MorphoAccount& morpho = *w.sections.at(1).morpho;
        QCOMPARE(morpho.markets.size(), 1);
        QVERIFY(*morpho.markets.at(0).health_factor > 1.78);
        QVERIFY(*morpho.markets.at(0).liquidation_price > 25000);
        QCOMPARE(*morpho.searched_markets, 365);

        const Wallet dust = decode_wallet(data_of("wallet_supplies"));
        QVERIFY(!dust.sections.at(0).aave->reserves.isEmpty());
        QCOMPARE(dust.sections.at(1).morpho->vaults.size(), 2);
    }

    void failed_wallet_section_keeps_the_other() {
        QJsonObject data = data_of("wallet").toObject();
        QJsonArray protocols = data.value("protocols").toArray();
        protocols[0] = QJsonObject{{"protocol", "aave-v3"}, {"data", QJsonValue()}, {"error", "node timeout"}};
        data["protocols"] = protocols;
        const Wallet w = decode_wallet(data);
        QCOMPARE(w.sections.at(0).error, QString("node timeout"));
        QVERIFY(!w.sections.at(0).aave.has_value());
        QVERIFY(w.sections.at(1).morpho.has_value());
    }

    void borrower_rankings() {
        const Borrowers aave = decode_borrowers(data_of("borrowers_aave"));
        QVERIFY(!aave.pending);
        QCOMPARE(aave.rows.size(), 2);
        QCOMPARE(*aave.matching, 3180.0);
        QCOMPARE(*aave.rows.at(0).debt_value, 14.15908029);
        QCOMPARE(*aave.rows.at(0).health_factor, 0.0); // a real zero stays a zero
        const Borrowers morpho = decode_borrowers(data_of("borrowers_morpho"));
        QCOMPARE(*morpho.unreadable, 114.0);
        QVERIFY(!morpho.unreadable_error.isEmpty());
        QVERIFY(!morpho.rows.at(0).market.isEmpty());
        // A field added later is ignored; a missing one stays unknown.
        const Borrowers newer = decode_borrowers(
            QJsonObject{{"below_min_debt", 7}, {"borrowers", QJsonArray{QJsonObject{{"user", "0x1"}}}}});
        QVERIFY(!newer.matching.has_value());
        QVERIFY(!newer.rows.at(0).health_factor.has_value());
    }

    void aave_v4_rows_and_spokes() {
        const Borrowers b = decode_borrowers(data_of("borrowers_v4_live"));
        QCOMPARE(b.protocol, QString("aave-v4"));
        QCOMPARE(b.rows.size(), 4);
        QCOMPARE(b.rows.at(0).spoke_name, QString("Main"));
        QVERIFY(b.rows.at(0).spoke.startsWith("0x94e7"));
        QVERIFY(b.rows.at(0).market.isEmpty());
        const auto spokes = decode_spokes(data_of("reserves_v4"));
        QCOMPARE(spokes.size(), 6);
        QCOMPARE(spokes.at(0).name, QString("Main"));
        QCOMPARE(spokes.at(0).address, b.rows.at(0).spoke);
    }

    void live_answers_and_their_audit() {
        const Borrowers b = decode_borrowers(data_of("borrowers_v4_live"));
        QVERIFY(b.live.has_value());
        QVERIFY(b.live->snapshot_block && *b.live->snapshot_block > 0);
        QCOMPARE(*b.live->checked, 50.0);
        QCOMPARE(b.live->mismatches, 0);
        // An older server, and any ordinary ranking, says nothing of it.
        QVERIFY(!decode_borrowers(data_of("borrowers_aave")).live.has_value());
        const QJsonObject mismatch{{"user", "0xab"}, {"resolved_by_reread", false}};
        const QJsonObject mended{{"user", QJsonValue()}, {"resolved_by_reread", true}};
        const Borrowers bad = decode_borrowers(QJsonObject{
            {"live", QJsonObject{{"audit", QJsonObject{{"checked", 50},
                                                       {"mismatches", QJsonArray{mismatch, mended}},
                                                       {"mismatches_total", 3}}}}}});
        QCOMPARE(bad.live->mismatches, 2);
        QCOMPARE(bad.live->unresolved, 1);
        QCOMPARE(bad.live->mismatched, QStringList({"0xab"}));
        QCOMPARE(*bad.live->mismatches_total, 3.0);
    }

    void job_tickets_and_jobs() {
        qint64 id = 0;
        QVERIFY(decode_job_ticket(QJsonObject{{"job_id", 7}, {"status", "/defi/v1/jobs/7"}}, &id));
        QCOMPARE(id, 7);
        QVERIFY(!decode_job_ticket(fixture("borrowers_aave"), &id));
        const Job job = decode_job(QJsonObject{
            {"id", 2}, {"state", "running"}, {"done", 2000}, {"total", 10899}, {"error", QJsonValue()}});
        QCOMPARE(job.state, QString("running"));
        QCOMPARE(*job.total, 10899.0);
        QVERIFY(job.error.isEmpty());
    }

    void pool_history_keeps_gaps() {
        const History h = decode_history(data_of("history_pool"));
        QCOMPARE(h.interval, QString("1h"));
        QCOMPARE(h.token0.symbol, QString("USDC"));
        QCOMPARE(h.points.size(), 4);
        QVERIFY(h.points.at(0).close.has_value());
        QVERIFY(*h.points.at(0).low <= *h.points.at(0).high);
        QCOMPARE(*h.points.at(0).volume0, 317197.836332);
        // No swaps: no price, and not a zero.
        QVERIFY(!h.points.at(1).close.has_value());
        QVERIFY(!h.points.at(1).high.has_value());
    }

    void lending_history() {
        for (const char* name : {"history_aave", "history_morpho"}) {
            const History h = decode_history(data_of(name));
            QCOMPARE(h.points.size(), 4);
            QVERIFY(*h.points.at(0).borrow_apy > *h.points.at(0).supply_apy);
            QVERIFY(h.points.at(0).utilisation.has_value());
            QVERIFY(h.state_complete);
        }
    }

    void borrower_filters_and_bad_debt() {
        const Borrowers b = decode_borrowers(data_of("borrowers_filtered"));
        QCOMPARE(b.filter_unit, QString("loan_token"));
        QVERIFY(!b.min_debt.has_value());
        QCOMPARE(*b.min_debt_usd, 100.0);
        QCOMPARE(*b.excluded, 5737.0);
        QCOMPARE(*b.bad_debtors, 385.0);
        QVERIFY(b.rows.at(0).bad_debt);
    }

    void described_borrower_rows() {
        const Borrowers list = decode_borrowers(data_of("borrowers_described"));
        const Borrower& unpriced = list.rows.at(0);
        QCOMPARE(unpriced.loan_token.symbol, QString("lvlUSD"));
        QCOMPARE(*unpriced.lltv, 0.915);
        QVERIFY(!unpriced.debt_usd.has_value()); // no price is not zero
        QVERIFY(unpriced.abandoned);
        QCOMPARE(*list.rows.at(1).debt_usd, 937.58);
        const Borrower& nameless = list.rows.at(3);
        QVERIFY(nameless.collateral_token.symbol.startsWith("0x50d2"));
        QVERIFY(nameless.collateral_token.symbol.contains("…"));
        QVERIFY(!nameless.abandoned); // unknown is not marked
        const Borrowers usd = decode_borrowers(data_of("borrowers_debt_usd"));
        QCOMPARE(*usd.excluded_abandoned, 1802.0);
        QCOMPARE(*usd.excluded_unpriced, 1159.0);
        // An older server says none of it.
        const Borrowers old = decode_borrowers(data_of("borrowers_morpho"));
        QVERIFY(!old.excluded_abandoned.has_value());
        QVERIFY(!old.rows.at(0).debt_usd.has_value());
        QVERIFY(old.rows.at(0).loan_token.symbol.isEmpty());
    }

    void abandoned_and_nameless_markets() {
        const QJsonObject market{{"id", "0xm"},
                                 {"abandoned", true},
                                 {"loan_token", QJsonObject{{"address", "0x6b175474e89094c44da98b954eedeac495271d0f"}}},
                                 {"collateral_token", QJsonValue()}};
        const MorphoMarketPage page = decode_markets(QJsonObject{{"markets", QJsonArray{market}}});
        QVERIFY(page.markets.at(0).abandoned);
        QCOMPARE(page.markets.at(0).loan_symbol, QString("0x6b17…1d0f"));
        QVERIFY(page.markets.at(0).collateral_symbol.isEmpty()); // an idle market
    }

    void v4_pages() {
        const PoolList list = decode_pools(data_of("pools_v4_page"));
        QCOMPARE(*list.v4_total, 398);
        QCOMPARE(*list.v4_empty, 262);
        QCOMPARE(list.v4_offset, 0);
        QCOMPARE(list.v4_returned, 5);
    }

    void direction_uses_the_servers_figure() {
        const Pool pool = decode_pools(data_of("pools_v2_v3")).pools.at(1);
        QCOMPARE(*directed_price(pool.price, pool.price_inverse, false), 0.0006780502564105606);
        QCOMPARE(*directed_price(pool.price, pool.price_inverse, true), 1474.8169336204753);
        QVERIFY(!directed_price(std::nullopt, pool.price_inverse, false).has_value());
        QCOMPARE(price_unit("USDC", "WETH", false), QString("WETH per USDC"));
        QCOMPARE(price_unit("USDC", "WETH", true), QString("USDC per WETH"));
    }

    void depth_reads_in_both_directions() {
        const DepthSides native = depth_sides(2, false);
        QCOMPARE(native.below_token, 1);
        QCOMPARE(native.above_token, 0);
        QCOMPARE(native.below_pct, 2.0);
        QCOMPARE(native.above_pct, 2.0);
        const DepthSides inverted = depth_sides(2, true);
        QCOMPARE(inverted.below_token, 0);
        QCOMPARE(inverted.above_token, 1);
        QCOMPARE(inverted.below_pct, 100.0 * (1 - 1 / 1.02));
        QCOMPARE(inverted.above_pct, 100.0 * (1 / 0.98 - 1));
    }

    void pools_far_from_the_deepest_price() {
        const auto pool = [](const char* id, const char* liquidity, double price) {
            return decode_pool(QJsonObject{{"protocol", "uniswap_v3"},
                                           {"id", id},
                                           {"token0", QJsonObject{{"address", "0xa"}}},
                                           {"token1", QJsonObject{{"address", "0xb"}}},
                                           {"liquidity", liquidity},
                                           {"price", price},
                                           {"price_inverse", 1 / price}});
        };
        QVector<Pool> pools{pool("thin", "10", 2248), pool("deep", "1000", 1475), pool("close", "20", 1500)};
        sort_pools(pools);
        const Pool* reference = price_reference(pools);
        QVERIFY(reference);
        QCOMPARE(reference->id, QString("deep"));
        QVERIFY(!price_deviation(*reference, *reference, false).has_value());
        QVERIFY(std::fabs(*price_deviation(pools.at(1), *reference, false)) < kPriceDeviationLimit);
        QVERIFY(*price_deviation(pools.at(2), *reference, false) > 0.5);
        QVERIFY(*price_deviation(pools.at(2), *reference, true) < -0.3); // the same pool, inverted
        Pool other = pools.at(2);
        other.tokens[0].address = "0xc";
        QVERIFY(!price_deviation(other, *reference, false).has_value());
    }

    void amounts_are_exact_for_18_decimals() {
        QString raw;
        QVERIFY(amount_to_raw("1", 18, &raw));
        QCOMPARE(raw, QString("1000000000000000000"));
        QVERIFY(amount_to_raw("123456789.123456789012345678", 18, &raw));
        QCOMPARE(raw, QString("123456789123456789012345678"));
        QCOMPARE(raw_to_amount(raw, 18), QString("123456789.123456789012345678"));
        QVERIFY(amount_to_raw("0.000000000000000001", 18, &raw));
        QCOMPARE(raw, QString("1"));
        QVERIFY(amount_to_raw(".5", 6, &raw));
        QCOMPARE(raw, QString("500000"));
        QVERIFY(amount_to_raw("2.5000", 1, &raw)); // trailing zeros are not precision
        QCOMPARE(raw, QString("25"));
        for (const char* bad : {"", ".", "0", "-1", "1,5", "1e3", "abc", "0.0000000000000000001"})
            QVERIFY2(!amount_to_raw(bad, 18, &raw), bad);
        QCOMPARE(raw_to_amount("1", 18), QString("0.000000000000000001"));
        QCOMPARE(raw_to_amount("1500000", 6), QString("1.5"));
    }

    void addresses_and_ids() {
        QVERIFY(is_address("0x88e6a0c2ddd26feeb64f039a2c41296fcb3f5640"));
        QVERIFY(!is_address("0x88e6"));
        QVERIFY(!is_address("0x88e6a0c2ddd26feeb64f039a2c41296fcb3f5640/x"));
        QVERIFY(!is_address("0x88e6a0c2ddd26feeb64f039a2c41296fcb3f5640\n"));
        QVERIFY(is_pool_id("0x" + QString(64, 'a')));
        QVERIFY(!is_pool_id("0x" + QString(63, 'a')));
    }

    void unknown_is_a_dash_never_zero() {
        QCOMPARE(format_compact(std::nullopt), dash());
        QCOMPARE(format_usd(std::nullopt), dash());
        QCOMPARE(format_percent(std::nullopt), dash());
        QCOMPARE(format_price(std::nullopt), dash());
        QCOMPARE(format_fee(std::nullopt), dash());
        QCOMPARE(format_fee(500), QString("0.05%"));
        QCOMPARE(format_percent(0.013777659869440666), QString("1.38%"));
        QCOMPARE(format_compact(2252542.99), QString("2.25M"));
    }
};

QTEST_GUILESS_MAIN(TstDefiDecode)
#include "tst_defi_decode.moc"
