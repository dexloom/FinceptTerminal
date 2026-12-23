// src/services/defi/DefiDecode.h
//
// Pure decoding of the DeFi data server's answers and the exact arithmetic the
// screen needs. Qt Core only; unit-tested by tests/tst_defi.cpp.
#pragma once
#include "services/defi/DefiModels.h"

#include <QJsonObject>
#include <QJsonValue>

namespace fincept::services::defi {

// ── Envelope and errors ──────────────────────────────────────────────────────
/// The envelope's fields; false (with `error`) when `root` has no "data".
bool decode_envelope(const QJsonObject& root, Envelope* envelope, QJsonValue* data, QString* error);
/// `{code, error, msg}` → "msg" (else "error"); empty when `root` is no error body.
QString decode_error_body(const QJsonObject& root, int* code = nullptr);

// ── Data ─────────────────────────────────────────────────────────────────────
QVector<Chain> decode_chains(const QJsonObject& root);
/// `/pools` (a list) and `/pools/{id}` (one pool) alike.
PoolList decode_pools(const QJsonValue& data);
Pool decode_pool(const QJsonObject& o);
LiquidityMap decode_liquidity(const QJsonValue& data);
QuoteResult decode_quotes(const QJsonValue& data);
QVector<AaveReserve> decode_reserves(const QJsonValue& data);
/// The spokes of `/lending/aave-v4/reserves` (their reserves are not read).
QVector<AaveSpoke> decode_spokes(const QJsonValue& data);
MorphoMarketPage decode_markets(const QJsonValue& data);
MorphoVaultPage decode_vaults(const QJsonValue& data);
Wallet decode_wallet(const QJsonValue& data);
/// "data" of a ranking. Fields it does not know are ignored.
Borrowers decode_borrowers(const QJsonValue& data);
/// A 202 body ({"job_id","status"}): sets `job_id`.
bool decode_job_ticket(const QJsonObject& root, qint64* job_id);
/// The entry `name` of /indexes (no envelope); false when the answer is not an index list.
bool decode_borrower_index(const QJsonObject& root, const QString& name, BorrowerIndex* out);
/// "data" of a pool, Aave reserve or Morpho market history.
History decode_history(const QJsonValue& data);
/// GET /jobs/{id}; no envelope.
Job decode_job(const QJsonObject& root);

// ── What this version can work with ─────────────────────────────────────────
bool protocol_supported(const QString& protocol);
bool liquidity_model_supported(const QString& model);

// ── Pools ────────────────────────────────────────────────────────────────────
/// No liquidity: its price is meaningless.
bool pool_is_empty(const Pool& pool);
/// Liquidity at the current price (v3 / v4: L; v2: √(reserve0·reserve1)) — comparable
/// between the pools of one pair. Unset for protocols this version does not know.
OptNum pool_depth(const Pool& pool);
/// Pools this far from the deepest one's price are marked.
inline constexpr double kPriceDeviationLimit = 0.05;
/// The deepest pool of a sorted list that has a price: what the others are compared with.
const Pool* price_reference(const QVector<Pool>& sorted);
/// price / reference price − 1, in the shown direction. Unset for the reference itself, for an empty
/// pool, without a price on either side, and for a pool of other tokens.
OptNum price_deviation(const Pool& pool, const Pool& reference, bool inverted);

/// A depth entry as seen in the shown price direction: how far below and above the price it reaches
/// (percent of the shown price) and which token the pool holds in each of those stretches.
struct DepthSides {
    double below_pct = 0;
    double above_pct = 0;
    int below_token = 1; ///< 0 or 1
    int above_token = 0;
};
/// `pct` is the server's: ±pct of the price in token1 per token0, where token1 is held below the
/// price and token0 above. Inverted, the sides swap and the percentages change with them.
DepthSides depth_sides(double pct, bool inverted);
/// Deepest first, pools of unknown depth after them, empty pools last.
void sort_pools(QVector<Pool>& pools);

// ── Price direction ──────────────────────────────────────────────────────────
/// The server's own figure for the chosen direction (never 1 / the other one).
OptNum directed_price(const OptNum& price, const OptNum& price_inverse, bool inverted);
/// "token1 per token0", or the reverse when `inverted`.
QString price_unit(const QString& symbol0, const QString& symbol1, bool inverted);

// ── Exact amounts ────────────────────────────────────────────────────────────
/// "1.5" with 18 decimals → "1500000000000000000". False for anything that is not
/// a plain positive decimal number, or has more places than the token has.
bool amount_to_raw(const QString& text, int decimals, QString* raw);
/// The exact inverse: "1500000000000000000", 18 → "1.5".
QString raw_to_amount(const QString& raw, int decimals);
bool is_zero_raw(const QString& raw);

// ── Input validation ─────────────────────────────────────────────────────────
bool is_address(const QString& text); ///< 0x + 40 hex digits
bool is_pool_id(const QString& text); ///< an address, or a v4 id (0x + 64 hex digits)

// ── Display ──────────────────────────────────────────────────────────────────
// An unset value is a dash, never 0.
QString dash();
QString format_compact(const OptNum& v); ///< 2.25M, 1,437.67, 0.000678
QString format_usd(const OptNum& v);
QString format_price(const OptNum& v);
QString format_percent(const OptNum& fraction); ///< 0.0138 → 1.38%
QString format_fee(const std::optional<int>& pips);

} // namespace fincept::services::defi
