// src/services/defi/DefiDecode.cpp
#include "services/defi/DefiDecode.h"

#include <QJsonArray>
#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace fincept::services::defi {

namespace {

OptNum defi_num(const QJsonValue& v) {
    if (v.isDouble())
        return v.toDouble();
    if (v.isString()) {
        bool ok = false;
        const double d = v.toString().toDouble(&ok);
        if (ok && std::isfinite(d))
            return d;
    }
    return std::nullopt;
}

std::optional<int> defi_int(const QJsonValue& v) {
    const OptNum n = defi_num(v);
    if (!n)
        return std::nullopt;
    return static_cast<int>(*n);
}

/// `{raw, amount | value, usd}`; a bare string is a raw integer.
Amount defi_amount(const QJsonValue& v) {
    Amount a;
    if (v.isString()) {
        a.raw = v.toString();
        return a;
    }
    const QJsonObject o = v.toObject();
    a.raw = o.value("raw").toString();
    a.amount = defi_num(o.contains("amount") ? o.value("amount") : o.value("value"));
    a.usd = defi_num(o.value("usd"));
    return a;
}

/// Strings, or objects naming what they are about — warnings and errors.
QStringList defi_texts(const QJsonValue& v) {
    QStringList out;
    const QJsonArray array = v.toArray();
    for (const QJsonValue& item : array) {
        if (item.isString()) {
            out << item.toString();
            continue;
        }
        const QJsonObject o = item.toObject();
        for (const char* key : {"msg", "message", "type", "error"}) {
            const QString text = o.value(QLatin1String(key)).toString();
            if (!text.isEmpty()) {
                out << text;
                break;
            }
        }
    }
    return out;
}

Token defi_token(const QJsonValue& v) {
    const QJsonObject o = v.toObject();
    Token t;
    t.address = o.value("address").toString();
    t.symbol = o.value("symbol").toString();
    t.name = o.value("name").toString();
    t.decimals = defi_int(o.value("decimals"));
    return t;
}

/// The symbol, else the short address: some tokens do not say what they are called.
QString defi_token_label(const Token& t) {
    if (!t.symbol.isEmpty() || t.address.isEmpty())
        return t.symbol;
    return t.address.left(6) + QStringLiteral("…") + t.address.right(4);
}

Quote defi_quote(const QJsonValue& value) {
    const QJsonObject q = value.toObject();
    Quote quote;
    quote.amount_in = defi_amount(q.value("amount_in"));
    quote.amount_out = defi_amount(q.value("amount_out"));
    quote.fee = defi_amount(q.value("fee"));
    quote.execution_price = defi_num(q.value("execution_price"));
    quote.price_impact_pct = defi_num(q.value("price_impact_pct"));
    quote.error = q.value("error_detail").toString();
    if (quote.error.isEmpty())
        quote.error = q.value("error").toString();
    return quote;
}

void defi_curve_liquidity(const QJsonObject& o, LiquidityMap& m) {
    const QJsonArray composition = o.value("composition").toArray();
    for (const QJsonValue& value : composition) {
        const QJsonObject c = value.toObject();
        CurveCoin coin;
        coin.symbol = c.value("symbol").toString();
        coin.balance = defi_amount(c.value("balance"));
        coin.value = defi_num(c.value("value"));
        coin.valuation = c.value("valuation").toString();
        coin.share_pct = defi_num(c.value("share_pct"));
        coin.deviation_pct = defi_num(c.value("deviation_pct"));
        m.composition << coin;
    }
    m.balanced_share_pct = defi_num(o.value("balanced_share_pct"));
    m.imbalance_pct = defi_num(o.value("imbalance_pct"));
    m.total_value = defi_num(o.value("total_value"));
    m.value_unit = o.value("value_unit").toString();

    const QJsonObject s = o.value("slippage").toObject();
    m.slippage.token_in = defi_token(s.value("token_in"));
    m.slippage.token_out = defi_token(s.value("token_out"));
    m.slippage.fee_pct = defi_num(s.value("fee").toObject().value("pct"));
    m.slippage.fee_dynamic = s.value("fee").toObject().value("dynamic").toBool();
    const QJsonArray sizes = s.value("sizes_pct").toArray();
    const QJsonArray quotes = s.value("quotes").toArray();
    for (int i = 0; i < std::min(sizes.size(), quotes.size()); ++i) {
        m.slippage.sizes_pct << sizes.at(i).toDouble();
        m.slippage.quotes << defi_quote(quotes.at(i));
    }
}

/// `account.total_debt` is `{base, usd}`.
OptNum defi_usd(const QJsonValue& v) {
    return defi_num(v.toObject().value("usd"));
}

AaveAccount defi_aave_account(const QJsonObject& data) {
    AaveAccount a;
    const QJsonObject account = data.value("account").toObject();
    a.collateral_usd = defi_usd(account.value("total_collateral"));
    a.debt_usd = defi_usd(account.value("total_debt"));
    a.available_borrows_usd = defi_usd(account.value("available_borrows"));
    a.liquidation_threshold_bps = defi_num(account.value("current_liquidation_threshold_bps"));
    a.ltv_bps = defi_num(account.value("ltv_bps"));
    const QString debt_base = account.value("total_debt").toObject().value("base").toString();
    a.has_debt = !debt_base.isEmpty() && !is_zero_raw(debt_base);
    // An 18-decimal integer string; an account without debt has none (or the maximum uint).
    if (const OptNum hf = defi_num(account.value("health_factor")); hf && *hf / 1e18 < 1e12)
        a.health_factor = *hf / 1e18;

    const QJsonArray reserves = data.value("reserves").toArray();
    for (const QJsonValue& value : reserves) {
        const QJsonObject o = value.toObject();
        AaveUserReserve r;
        r.asset = o.value("asset").toString();
        r.symbol = o.value("symbol").toString();
        r.supplied = defi_amount(o.value("supplied"));
        r.borrowed = defi_amount(o.value("variable_debt"));
        r.collateral = o.value("collateral").toBool();
        r.supply_apy = defi_num(o.value("supply").toObject().value("apy"));
        r.borrow_apy = defi_num(o.value("borrow").toObject().value("apy"));
        r.errors = defi_texts(o.value("errors"));
        const bool held = (!r.supplied.raw.isEmpty() && !is_zero_raw(r.supplied.raw)) ||
                          (!r.borrowed.raw.isEmpty() && !is_zero_raw(r.borrowed.raw));
        // A reserve that could not be read is kept: its balance is unknown, not zero.
        if (held || !r.errors.isEmpty())
            a.reserves << r;
    }
    return a;
}

MorphoAccount defi_morpho_account(const QJsonObject& data) {
    MorphoAccount a;
    const QJsonArray markets = data.value("markets").toArray();
    for (const QJsonValue& value : markets) {
        const QJsonObject o = value.toObject();
        MorphoPosition p;
        p.market_id = o.value("market_id").toString();
        p.loan_symbol = o.value("loan_token").toObject().value("symbol").toString();
        p.collateral_symbol = o.value("collateral_token").toObject().value("symbol").toString();
        p.supplied = defi_amount(o.value("supplied"));
        p.borrowed = defi_amount(o.value("borrowed"));
        p.collateral = defi_amount(o.value("collateral"));
        p.collateral_usd = p.collateral.usd;
        p.health_factor = defi_num(o.value("health_factor_value"));
        p.liquidation_price = defi_num(o.value("liquidation_price").toObject().value("value"));
        p.oracle_price = defi_num(o.value("oracle_price").toObject().value("value"));
        p.ltv = defi_num(o.value("ltv"));
        p.lltv = defi_num(o.value("lltv"));
        p.healthy = o.value("healthy").toBool(true);
        p.warnings = defi_texts(o.value("warnings"));
        p.errors = defi_texts(o.value("errors"));
        bool held = false;
        for (const Amount* amount : {&p.supplied, &p.borrowed, &p.collateral})
            held = held || (!amount->raw.isEmpty() && !is_zero_raw(amount->raw));
        if (held || !p.errors.isEmpty())
            a.markets << p;
    }
    const QJsonArray vaults = data.value("vaults").toArray();
    for (const QJsonValue& value : vaults) {
        const QJsonObject o = value.toObject();
        MorphoVaultPosition v;
        v.vault = o.value("vault").toString();
        v.version = o.value("version").toString();
        v.asset_symbol = o.value("asset").toObject().value("symbol").toString();
        v.assets = defi_amount(o.value("assets"));
        v.errors = defi_texts(o.value("errors"));
        if (!v.errors.isEmpty() || !is_zero_raw(v.assets.raw))
            a.vaults << v;
    }
    const QJsonObject searched = data.value("searched").toObject();
    for (const char* kind : {"markets", "vaults"}) {
        const QJsonObject s = searched.value(QLatin1String(kind)).toObject();
        const bool markets_kind = qstrcmp(kind, "markets") == 0;
        (markets_kind ? a.searched_markets : a.searched_vaults) = defi_int(s.value("count"));
        const QString note = s.value("note").toString();
        if (!note.isEmpty())
            a.notes << note;
        if (const int missing = static_cast<int>(s.value("not_found").toArray().size()); missing > 0)
            a.notes << QStringLiteral("%1 %2 not found").arg(missing).arg(QLatin1String(kind));
        if (s.value("stale").toBool())
            a.notes << QStringLiteral("the list of %1 is stale").arg(QLatin1String(kind));
    }
    return a;
}

} // namespace

// ── Envelope and errors ──────────────────────────────────────────────────────

bool decode_envelope(const QJsonObject& root, Envelope* envelope, QJsonValue* data, QString* error) {
    if (!root.contains("data")) {
        if (error) {
            const QString msg = decode_error_body(root);
            *error = msg.isEmpty() ? QStringLiteral("unexpected answer: no data") : msg;
        }
        return false;
    }
    envelope->chain = root.value("chain").toInt();
    envelope->block = root.value("block").toInteger();
    envelope->block_hash = root.value("block_hash").toString();
    envelope->ts = root.value("ts").toInteger();
    if (const OptNum age = defi_num(root.value("age_s")))
        envelope->age_s = static_cast<qint64>(*age);
    envelope->cached = root.value("cached").toBool();
    envelope->source = root.value("source").toString();
    *data = root.value("data");
    return true;
}

QString decode_error_body(const QJsonObject& root, int* code) {
    if (code)
        *code = root.value("code").toInt();
    const QString msg = root.value("msg").toString();
    return msg.isEmpty() ? root.value("error").toString() : msg;
}

// ── Data ─────────────────────────────────────────────────────────────────────

QVector<Chain> decode_chains(const QJsonObject& root) {
    // /chains answers without the envelope.
    QJsonArray array = root.value("chains").toArray();
    if (array.isEmpty())
        array = root.value("data").toObject().value("chains").toArray();
    QVector<Chain> out;
    for (const QJsonValue& value : std::as_const(array)) {
        const QJsonObject o = value.toObject();
        Chain c;
        c.id = o.value("chain").toInt();
        const QJsonArray protocols = o.value("protocols").toArray();
        for (const QJsonValue& p : protocols)
            c.protocols << p.toString();
        if (c.id > 0)
            out << c;
    }
    return out;
}

Pool decode_pool(const QJsonObject& o) {
    Pool p;
    p.protocol = o.value("protocol").toString();
    p.id = o.value("id").toString();
    p.fee_pips = defi_int(o.value("fee_pips"));
    p.price = defi_num(o.value("price"));
    p.price_inverse = defi_num(o.value("price_inverse"));
    p.liquidity = o.value("liquidity").toString();
    p.reserve0 = defi_amount(o.value("reserve0"));
    p.reserve1 = defi_amount(o.value("reserve1"));

    p.name = o.value("name").toString();
    const QJsonObject fee = o.value("fee").toObject();
    p.fee_pct = defi_num(fee.value("pct"));
    p.fee_dynamic = fee.value("dynamic").toBool();
    const QJsonArray underlying = o.value("underlying_coins").toArray();
    for (const QJsonValue& coin : underlying)
        p.underlying << defi_token(coin);
    const QJsonObject pair = o.value("pair").toObject();
    p.pair_index0 = defi_int(pair.value("index0"));
    p.pair_index1 = defi_int(pair.value("index1"));
    p.pair_underlying = pair.value("underlying").toBool();

    if (o.contains("token0")) {
        p.tokens << defi_token(o.value("token0")) << defi_token(o.value("token1"));
        p.balances << defi_amount(o.value("balance0")) << defi_amount(o.value("balance1"));
    } else {
        // Pools of more than two coins: a list, however it is named.
        const QJsonArray list = o.value(o.contains("tokens") ? "tokens" : "coins").toArray();
        const QJsonArray balances = o.value("balances").toArray();
        for (int i = 0; i < list.size(); ++i) {
            const QJsonObject entry = list.at(i).toObject();
            p.tokens << defi_token(entry.contains("token") ? entry.value("token") : list.at(i));
            p.balances << defi_amount(entry.contains("balance") ? entry.value("balance") : balances.at(i));
        }
    }
    p.warnings = defi_texts(o.value("v4").toObject().value("warnings"));
    p.warnings += defi_texts(o.value("warnings"));
    return p;
}

PoolList decode_pools(const QJsonValue& data) {
    PoolList out;
    const QJsonObject o = data.toObject();
    if (o.contains("pools")) {
        const QJsonArray pools = o.value("pools").toArray();
        for (const QJsonValue& value : pools)
            out.pools << decode_pool(value.toObject());
    } else if (o.contains("protocol")) {
        out.pools << decode_pool(o);
    }
    const QJsonArray errors = o.value("errors").toArray();
    for (const QJsonValue& value : errors) {
        const QJsonObject e = value.toObject();
        QString text = value.toString();
        if (text.isEmpty()) {
            text = decode_error_body(e);
            const QString protocol = e.value("protocol").toString();
            if (!protocol.isEmpty())
                text = protocol + QStringLiteral(": ") + (text.isEmpty() ? QStringLiteral("failed") : text);
        }
        if (!text.isEmpty())
            out.errors << text;
    }
    out.curve_total = defi_int(o.value("curve").toObject().value("total"));
    const QJsonObject v4 = o.value("v4").toObject();
    if (v4.contains("complete")) {
        out.v4_complete = v4.value("complete").toBool();
        out.v4_note = v4.value("note").toString();
    }
    out.v4_total = defi_int(v4.value("total"));
    out.v4_empty = defi_int(v4.value("empty"));
    out.v4_offset = v4.value("offset").toInt();
    out.v4_returned = v4.value("returned").toInt();
    return out;
}

LiquidityMap decode_liquidity(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    LiquidityMap m;
    m.protocol = o.value("protocol").toString();
    m.id = o.value("id").toString();
    m.token0 = defi_token(o.value("token0"));
    m.token1 = defi_token(o.value("token1"));
    m.model = o.value("model").toString();
    m.price = defi_num(o.value("price"));
    m.price_inverse = defi_num(o.value("price_inverse"));
    m.range_pct = defi_num(o.value("range").toObject().value("pct"));
    if (!liquidity_model_supported(m.model))
        return m; // another model's fields mean something else
    if (m.model == QLatin1String("curve_composition")) {
        defi_curve_liquidity(o, m);
        return m;
    }

    QJsonArray bins = o.value("bins").toArray();
    if (bins.isEmpty())
        bins = o.value("segments").toArray();
    for (const QJsonValue& value : std::as_const(bins)) {
        const QJsonObject b = value.toObject();
        const OptNum lower = defi_num(b.value("price_lower"));
        const OptNum upper = defi_num(b.value("price_upper"));
        if (!lower || !upper || *lower <= 0 || *upper <= *lower)
            continue;
        m.bins << Bin{*lower, *upper, defi_amount(b.value("amount0")), defi_amount(b.value("amount1"))};
    }
    const QJsonArray depth = o.value("depth").toArray();
    for (const QJsonValue& value : depth) {
        const QJsonObject d = value.toObject();
        m.depth << Depth{d.value("pct").toDouble(), defi_amount(d.value("amount0")), defi_amount(d.value("amount1"))};
    }
    return m;
}

QuoteResult decode_quotes(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    QuoteResult r;
    r.token_in = defi_token(o.value("token_in"));
    r.token_out = defi_token(o.value("token_out"));
    r.fee_pips = defi_int(o.value("fee_pips"));
    const QJsonArray quotes = o.value("quotes").toArray();
    for (const QJsonValue& value : quotes)
        r.quotes << defi_quote(value);
    const QJsonObject fee = o.value("fee").toObject();
    r.fee_pct = defi_num(fee.value("pct"));
    return r;
}

QVector<AaveReserve> decode_reserves(const QJsonValue& data) {
    QVector<AaveReserve> out;
    const QJsonArray reserves = data.toObject().value("reserves").toArray();
    for (const QJsonValue& value : reserves) {
        const QJsonObject o = value.toObject();
        AaveReserve r;
        r.asset = o.value("asset").toString();
        r.symbol = o.value("symbol").toString();
        r.name = o.value("name").toString();
        r.supplied = defi_amount(o.value("total_supplied"));
        r.borrowed = defi_amount(o.value("total_borrowed"));
        r.utilisation = defi_num(o.value("utilisation").toObject().value("value"));
        r.supply_apy = defi_num(o.value("supply").toObject().value("apy"));
        r.borrow_apy = defi_num(o.value("borrow").toObject().value("apy"));
        r.ltv_bps = defi_num(o.value("ltv_bps"));
        r.liquidation_threshold_bps = defi_num(o.value("liquidation_threshold_bps"));
        const QJsonObject flags = o.value("flags").toObject();
        // Only what a reader should notice: an inactive state, or something switched off.
        if (flags.contains("active") && !flags.value("active").toBool())
            r.flags << QStringLiteral("inactive");
        if (flags.value("frozen").toBool())
            r.flags << QStringLiteral("frozen");
        if (flags.value("paused").toBool())
            r.flags << QStringLiteral("paused");
        if (flags.contains("borrowing_enabled") && !flags.value("borrowing_enabled").toBool())
            r.flags << QStringLiteral("no_borrowing");
        if (flags.contains("collateral_enabled") && !flags.value("collateral_enabled").toBool())
            r.flags << QStringLiteral("no_collateral");
        if (flags.value("siloed_borrowing").toBool())
            r.flags << QStringLiteral("siloed");
        const QJsonValue ceiling = o.value("isolation_debt_ceiling");
        if (!ceiling.isNull() && !ceiling.isUndefined())
            r.flags << QStringLiteral("isolated");
        r.errors = defi_texts(o.value("errors"));
        out << r;
    }
    return out;
}

MorphoMarketPage decode_markets(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    MorphoMarketPage page;
    page.total = o.value("total").toInt();
    page.offset = o.value("offset").toInt();
    const QJsonArray markets = o.value("markets").toArray();
    for (const QJsonValue& value : markets) {
        const QJsonObject m = value.toObject();
        const QJsonObject state = m.value("state").toObject();
        const QJsonObject rates = m.value("rates").toObject();
        MorphoMarket market;
        market.id = m.value("id").toString();
        market.loan_symbol = defi_token_label(defi_token(m.value("loan_token")));
        // An idle market has no collateral token at all; a nameless one is shown by address.
        market.collateral_symbol = defi_token_label(defi_token(m.value("collateral_token")));
        market.abandoned = m.value("abandoned").toBool();
        market.lltv = defi_num(m.value("lltv_value"));
        market.supplied = defi_amount(state.value("total_supply_assets"));
        market.borrowed = defi_amount(state.value("total_borrow_assets"));
        market.liquidity = defi_amount(state.value("available_liquidity"));
        market.utilisation = defi_num(rates.value("utilisation"));
        market.supply_apy = defi_num(rates.value("supply_apy"));
        market.borrow_apy = defi_num(rates.value("borrow_apy"));
        market.warnings = defi_texts(m.value("warnings"));
        market.errors = defi_texts(m.value("errors"));
        page.markets << market;
    }
    return page;
}

MorphoVaultPage decode_vaults(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    MorphoVaultPage page;
    page.total = o.value("total").toInt();
    page.offset = o.value("offset").toInt();
    const QJsonArray vaults = o.value("vaults").toArray();
    for (const QJsonValue& value : vaults) {
        const QJsonObject v = value.toObject();
        MorphoVault vault;
        vault.address = v.value("address").toString();
        vault.version = v.value("version").toString();
        vault.name = v.value("name").toString();
        vault.asset_symbol = v.value("asset").toObject().value("symbol").toString();
        vault.total_assets = defi_amount(v.value("total_assets"));
        vault.fee = defi_num(v.value("fee_value"));
        vault.apy = defi_num(v.value("apy"));
        vault.net_apy = defi_num(v.value("net_apy"));
        vault.warnings = defi_texts(v.value("warnings"));
        vault.errors = defi_texts(v.value("errors"));
        page.vaults << vault;
    }
    return page;
}

Wallet decode_wallet(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    Wallet w;
    w.address = o.value("wallet").toString();
    const QJsonArray protocols = o.value("protocols").toArray();
    for (const QJsonValue& value : protocols) {
        const QJsonObject p = value.toObject();
        WalletSection s;
        s.protocol = p.value("protocol").toString();
        const QJsonValue error = p.value("error");
        s.error = error.isObject() ? decode_error_body(error.toObject()) : error.toString();
        const QJsonValue account = p.value("data");
        if (account.isObject()) {
            if (s.protocol == QLatin1String("aave-v3"))
                s.aave = defi_aave_account(account.toObject());
            else if (s.protocol == QLatin1String("morpho"))
                s.morpho = defi_morpho_account(account.toObject());
        }
        w.sections << s;
    }
    return w;
}

// ── What this version can work with ─────────────────────────────────────────

bool protocol_supported(const QString& protocol) {
    return protocol == QLatin1String("uniswap_v2") || protocol == QLatin1String("uniswap_v3") ||
           protocol == QLatin1String("uniswap_v4") || protocol == QLatin1String("curve");
}

bool liquidity_model_supported(const QString& model) {
    return model == QLatin1String("ticks") || model == QLatin1String("constant_product") ||
           model == QLatin1String("curve_composition");
}

// ── Pools ────────────────────────────────────────────────────────────────────

bool pool_is_empty(const Pool& pool) {
    if (!protocol_supported(pool.protocol))
        return false;
    if (pool.protocol == QLatin1String("curve"))
        return !pool.balances.isEmpty() && std::all_of(pool.balances.cbegin(), pool.balances.cend(), [](const Amount& a) {
            return !a.raw.isEmpty() && is_zero_raw(a.raw);
        });
    if (!pool.liquidity.isEmpty())
        return is_zero_raw(pool.liquidity);
    const QString& r0 = pool.reserve0.raw;
    const QString& r1 = pool.reserve1.raw;
    return (!r0.isEmpty() && is_zero_raw(r0)) || (!r1.isEmpty() && is_zero_raw(r1));
}

QVector<AaveSpoke> decode_spokes(const QJsonValue& data) {
    QVector<AaveSpoke> out;
    const QJsonArray spokes = data.toObject().value("spokes").toArray();
    for (const QJsonValue& value : spokes) {
        const QJsonObject o = value.toObject();
        const AaveSpoke spoke{o.value("spoke").toString(), o.value("name").toString()};
        if (!spoke.address.isEmpty())
            out.push_back(spoke);
    }
    return out;
}

Borrowers decode_borrowers(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    Borrowers out;
    out.protocol = o.value("protocol").toString();
    out.market = o.value("market").toString();
    out.index_block = defi_num(o.value("index_block"));
    out.debtors = defi_num(o.value("debtors"));
    out.matching = defi_num(o.value("matching"));
    out.unreadable = defi_num(o.value("unreadable"));
    out.unreadable_error = o.value("unreadable_error").toString();
    out.bad_debtors = defi_num(o.value("bad_debtors"));
    const QJsonObject filter = o.value("filter").toObject();
    out.filter_unit = filter.value("unit").toString();
    out.min_debt = defi_num(filter.value("min_debt"));
    out.min_debt_usd = defi_num(filter.value("min_debt_usd"));
    out.excluded = defi_num(filter.value("excluded"));
    out.excluded_bad_debt = defi_num(filter.value("excluded_bad_debt"));
    out.excluded_unpriced = defi_num(filter.value("excluded_unpriced"));
    out.excluded_abandoned = defi_num(filter.value("excluded_abandoned"));
    out.filter_default = filter.value("default").toBool(true);
    if (o.value("live").isObject()) {
        const QJsonObject live = o.value("live").toObject();
        const QJsonObject audit = live.value("audit").toObject();
        LiveInfo info;
        info.snapshot_block = defi_num(live.value("snapshot_block"));
        info.refreshed = defi_num(live.value("refreshed"));
        info.unfinalized = defi_num(live.value("unfinalized"));
        info.refresh_ms = defi_num(live.value("refresh_ms"));
        info.checked = defi_num(audit.value("checked"));
        info.checked_total = defi_num(audit.value("checked_total"));
        info.mismatches_total = defi_num(audit.value("mismatches_total"));
        const QJsonArray mismatches = audit.value("mismatches").toArray();
        for (const QJsonValue& value : mismatches) {
            const QJsonObject m = value.toObject();
            ++info.mismatches;
            info.unresolved += !m.value("resolved_by_reread").toBool();
            if (const QString user = m.value("user").toString(); !user.isEmpty())
                info.mismatched << user;
        }
        out.live = info;
    }
    for (const QJsonValue& value : o.value("borrowers").toArray()) {
        const QJsonObject row = value.toObject();
        Borrower b;
        b.user = row.value("user").toString();
        b.market = row.value("market").toString();
        b.spoke = row.value("spoke").toString();
        b.spoke_name = row.value("spoke_name").toString();
        b.health_factor = defi_num(row.value("hf"));
        b.collateral_value = defi_num(row.value("collateral_value"));
        b.debt_value = defi_num(row.value("debt_value"));
        b.bad_debt = row.value("bad_debt").toBool();
        b.loan_token = defi_token(row.value("loan_token"));
        b.collateral_token = defi_token(row.value("collateral_token"));
        b.loan_token.symbol = defi_token_label(b.loan_token);
        b.collateral_token.symbol = defi_token_label(b.collateral_token);
        b.lltv = defi_num(row.value("lltv_value"));
        b.debt_usd = defi_num(row.value("debt_usd"));
        b.abandoned = row.value("abandoned_market").toBool();
        out.rows.push_back(b);
    }
    return out;
}

bool decode_job_ticket(const QJsonObject& root, qint64* job_id) {
    if (!root.contains("job_id") || root.contains("data"))
        return false;
    *job_id = static_cast<qint64>(root.value("job_id").toDouble());
    return true;
}

bool decode_borrower_index(const QJsonObject& root, const QString& name, BorrowerIndex* out) {
    if (!root.value("indexes").isArray())
        return false;
    for (const QJsonValue& value : root.value("indexes").toArray()) {
        const QJsonObject o = value.toObject();
        if (o.value("index").toString() != name)
            continue;
        out->exists = o.value("checkpoint_block").isDouble();
        out->blocks_covered = o.value("blocks_covered").toDouble();
        out->start_block = o.value("start_block").toDouble();
        out->building = o.value("job").isObject();
    }
    return true; // an index that is not listed is not built
}

History decode_history(const QJsonValue& data) {
    const QJsonObject o = data.toObject();
    History out;
    out.interval = o.value("interval").toString();
    out.state_complete = o.value("state_complete").toBool(true);
    out.notes = defi_texts(o.value("notes"));
    out.token0 = defi_token(o.value("token0"));
    out.token1 = defi_token(o.value("token1"));
    for (const QJsonValue& value : o.value("points").toArray()) {
        const QJsonObject p = value.toObject();
        HistoryPoint point;
        point.ts = static_cast<qint64>(p.value("ts").toDouble());
        point.partial = p.value("partial").toBool();
        const QJsonObject price = p.value("price").toObject();
        point.open = defi_num(price.value("open"));
        point.high = defi_num(price.value("high"));
        point.low = defi_num(price.value("low"));
        point.close = defi_num(price.value("close"));
        point.volume0 = defi_amount(p.value("volume0")).amount;
        point.volume1 = defi_amount(p.value("volume1")).amount;
        const QJsonObject state = p.value("state").toObject();
        point.supply_apy = defi_num(state.value("supply_apy"));
        point.borrow_apy = defi_num(state.value("borrow_apy"));
        point.utilisation = defi_num(state.value("utilisation"));
        out.points.push_back(point);
    }
    return out;
}

Job decode_job(const QJsonObject& root) {
    Job job;
    job.id = static_cast<qint64>(root.value("id").toDouble());
    job.state = root.value("state").toString();
    job.done = defi_num(root.value("done"));
    job.total = defi_num(root.value("total"));
    job.error = root.value("error").toString();
    return job;
}

OptNum pool_depth(const Pool& pool) {
    // A Curve pool's depth depends on its curve, not on one L.
    if (!protocol_supported(pool.protocol) || pool.protocol == QLatin1String("curve"))
        return std::nullopt;
    bool ok = false;
    if (!pool.liquidity.isEmpty()) {
        const double l = pool.liquidity.toDouble(&ok);
        return ok ? OptNum(l) : std::nullopt;
    }
    const double r0 = pool.reserve0.raw.toDouble(&ok);
    if (!ok)
        return std::nullopt;
    const double r1 = pool.reserve1.raw.toDouble(&ok);
    return ok ? OptNum(std::sqrt(r0) * std::sqrt(r1)) : std::nullopt;
}

void sort_pools(QVector<Pool>& pools) {
    const auto rank = [](const Pool& p) { return pool_is_empty(p) ? 2 : (pool_depth(p) ? 0 : 1); };
    std::stable_sort(pools.begin(), pools.end(), [&rank](const Pool& a, const Pool& b) {
        const int ra = rank(a), rb = rank(b);
        if (ra != rb)
            return ra < rb;
        return ra == 0 && *pool_depth(a) > *pool_depth(b);
    });
}

// ── Price direction ──────────────────────────────────────────────────────────

const Pool* price_reference(const QVector<Pool>& sorted) {
    for (const Pool& pool : sorted) {
        if (!pool_is_empty(pool) && pool_depth(pool) && pool.price && *pool.price > 0 && pool.tokens.size() == 2)
            return &pool;
    }
    return nullptr;
}

OptNum price_deviation(const Pool& pool, const Pool& reference, bool inverted) {
    if (&pool == &reference || pool_is_empty(pool) || pool.tokens.size() != 2 || reference.tokens.size() != 2)
        return std::nullopt;
    const auto same = [](const Token& a, const Token& b) { return a.address.compare(b.address, Qt::CaseInsensitive) == 0; };
    if (!same(pool.tokens[0], reference.tokens[0]) || !same(pool.tokens[1], reference.tokens[1]))
        return std::nullopt;
    const OptNum mine = directed_price(pool.price, pool.price_inverse, inverted);
    const OptNum theirs = directed_price(reference.price, reference.price_inverse, inverted);
    if (!mine || !theirs || *theirs <= 0)
        return std::nullopt;
    return *mine / *theirs - 1.0;
}

DepthSides depth_sides(double pct, bool inverted) {
    if (!inverted)
        return {pct, pct, 1, 0};
    // p → 1/p: a price pct higher is pct/(1+pct) lower when inverted, and the reverse.
    return {pct / (1.0 + pct / 100.0), pct / (1.0 - pct / 100.0), 0, 1};
}

OptNum directed_price(const OptNum& price, const OptNum& price_inverse, bool inverted) {
    return inverted ? price_inverse : price;
}

QString price_unit(const QString& symbol0, const QString& symbol1, bool inverted) {
    return inverted ? QStringLiteral("%1 per %2").arg(symbol0, symbol1)
                    : QStringLiteral("%1 per %2").arg(symbol1, symbol0);
}

// ── Exact amounts ────────────────────────────────────────────────────────────

bool amount_to_raw(const QString& text, int decimals, QString* raw) {
    static const QRegularExpression rx(QStringLiteral("^([0-9]*)(?:\\.([0-9]*))?$"));
    const QRegularExpressionMatch m = rx.match(text.trimmed());
    if (!m.hasMatch() || decimals < 0 || decimals > 77)
        return false;
    const QString whole = m.captured(1);
    QString fraction = m.captured(2);
    if (whole.isEmpty() && fraction.isEmpty())
        return false;
    while (fraction.size() > decimals && fraction.endsWith(QLatin1Char('0')))
        fraction.chop(1);
    if (fraction.size() > decimals)
        return false;
    QString digits = whole + fraction + QString(decimals - fraction.size(), QLatin1Char('0'));
    qsizetype first = 0;
    while (first < digits.size() && digits.at(first) == QLatin1Char('0'))
        ++first;
    digits = digits.mid(first);
    // Zero is not an amount to quote; a uint256 has at most 78 digits.
    if (digits.isEmpty() || digits.size() > 78)
        return false;
    *raw = digits;
    return true;
}

QString raw_to_amount(const QString& raw, int decimals) {
    if (raw.isEmpty() || decimals < 0)
        return dash();
    QString digits = raw;
    if (digits.size() <= decimals)
        digits.prepend(QString(decimals - digits.size() + 1, QLatin1Char('0')));
    QString whole = digits.left(digits.size() - decimals);
    QString fraction = digits.right(decimals);
    while (fraction.endsWith(QLatin1Char('0')))
        fraction.chop(1);
    return fraction.isEmpty() ? whole : whole + QLatin1Char('.') + fraction;
}

bool is_zero_raw(const QString& raw) {
    return std::all_of(raw.cbegin(), raw.cend(), [](QChar c) { return c == QLatin1Char('0'); });
}

// ── Input validation ─────────────────────────────────────────────────────────

bool is_address(const QString& text) {
    static const QRegularExpression rx(QStringLiteral("\\A0x[0-9a-fA-F]{40}\\z"));
    return rx.match(text).hasMatch();
}

bool is_pool_id(const QString& text) {
    static const QRegularExpression rx(QStringLiteral("\\A0x(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})\\z"));
    return rx.match(text).hasMatch();
}

// ── Display ──────────────────────────────────────────────────────────────────

QString dash() {
    return QString(QChar(0x2014));
}

namespace {
/// `significant` digits without scientific notation for any ordinary magnitude.
QString defi_plain(double v, int significant) {
    if (v == 0)
        return QStringLiteral("0");
    const double a = std::fabs(v);
    if (a < 1e-12)
        return QString::number(v, 'e', 2);
    const int magnitude = static_cast<int>(std::floor(std::log10(a)));
    const int places = std::clamp(significant - 1 - magnitude, 0, 18);
    return QLocale(QLocale::English).toString(v, 'f', places);
}
} // namespace

QString format_compact(const OptNum& v) {
    if (!v || !std::isfinite(*v))
        return dash();
    const double a = std::fabs(*v);
    static const struct {
        double at;
        char suffix;
    } kScales[] = {{1e12, 'T'}, {1e9, 'B'}, {1e6, 'M'}};
    for (const auto& s : kScales) {
        if (a >= s.at * 0.999995)
            return QLocale(QLocale::English).toString(*v / s.at, 'f', 2) + QLatin1Char(s.suffix);
    }
    if (a >= 1000)
        return QLocale(QLocale::English).toString(*v, 'f', 2);
    return defi_plain(*v, 4);
}

QString format_usd(const OptNum& v) {
    if (!v || !std::isfinite(*v))
        return dash();
    if (*v != 0 && std::fabs(*v) < 0.01)
        return QStringLiteral("<$0.01");
    if (std::fabs(*v) < 1000)
        return QStringLiteral("$") + QString::number(*v, 'f', 2);
    return QStringLiteral("$") + format_compact(v);
}

QString format_price(const OptNum& v) {
    if (!v || !std::isfinite(*v))
        return dash();
    const double a = std::fabs(*v);
    if (a >= 1e12)
        return QString::number(*v, 'e', 3);
    return defi_plain(*v, a >= 1000 ? 7 : 6);
}

QString format_percent(const OptNum& fraction) {
    if (!fraction || !std::isfinite(*fraction))
        return dash();
    const double pct = *fraction * 100.0;
    if (pct != 0 && std::fabs(pct) < 0.01)
        return pct > 0 ? QStringLiteral("<0.01%") : QStringLiteral(">-0.01%");
    return QLocale(QLocale::English).toString(pct, 'f', 2) + QLatin1Char('%');
}

QString format_fee(const std::optional<int>& pips) {
    if (!pips)
        return dash();
    // A pip is a millionth: 500 → 0.05%.
    QString text = QString::number(*pips / 10000.0, 'f', 4);
    while (text.endsWith(QLatin1Char('0')))
        text.chop(1);
    if (text.endsWith(QLatin1Char('.')))
        text.chop(1);
    return text + QLatin1Char('%');
}

} // namespace fincept::services::defi
