// src/services/defi/DefiModels.h
//
// What the DeFi data server (/defi/v1) answers, as the DeFi screen reads it.
// Raw integers stay decimal strings; every float the server may send as null is
// an std::optional — null means unknown and is never shown as 0.
#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace fincept::services::defi {

using OptNum = std::optional<double>;

/// Which block an answer describes, and how old it was when it was sent.
struct Envelope {
    int chain = 0;
    qint64 block = 0;
    QString block_hash;
    qint64 ts = 0;
    std::optional<qint64> age_s;
    bool cached = false;
    QString source;
};

/// An on-chain integer (`raw`) with the server's decimal reading of it.
struct Amount {
    QString raw;
    OptNum amount;
    OptNum usd;
};

struct Token {
    QString address;
    QString symbol;
    QString name;
    std::optional<int> decimals;
};

struct Chain {
    int id = 0;
    QStringList protocols;
};

struct Pool {
    QString protocol;
    QString id;
    QString name;          ///< Curve pools are named; empty otherwise
    QVector<Token> tokens; ///< token0, token1 — or a Curve pool's coins
    std::optional<int> fee_pips; ///< Uniswap
    OptNum fee_pct;              ///< Curve, already a percentage
    bool fee_dynamic = false;
    QVector<Token> underlying;   ///< Curve lending / meta pools: the coins behind `tokens`
    std::optional<int> pair_index0; ///< discovery: which coin is data.token0 …
    std::optional<int> pair_index1; ///< … and token1
    bool pair_underlying = false;   ///< the indices point into `underlying`
    OptNum price;         ///< token1 per token0
    OptNum price_inverse; ///< token0 per token1
    QString liquidity;    ///< active liquidity (raw); empty = not sent
    QVector<Amount> balances; ///< index-aligned with `tokens`; unset amount = unknown
    Amount reserve0;
    Amount reserve1;
    QStringList warnings;
};

struct PoolList {
    QVector<Pool> pools;
    bool v4_complete = true;
    QString v4_note;
    QStringList errors;            ///< protocols that could not be searched
    std::optional<int> curve_total; ///< Curve pools for the pair; only the deepest are listed
    std::optional<int> v4_total;    ///< v4 pools come in pages of `v4_limit` from `v4_offset`
    std::optional<int> v4_empty;
    int v4_offset = 0;
    int v4_returned = 0;
};

struct Bin {
    double price_lower = 0; ///< token1 per token0
    double price_upper = 0;
    Amount amount0;
    Amount amount1;
};

struct Depth {
    double pct = 0;
    Amount amount0;
    Amount amount1;
};

struct Quote {
    Amount amount_in;
    Amount amount_out;
    Amount fee; ///< Uniswap: of the input coin. Curve: of the output coin.
    OptNum execution_price;
    OptNum price_impact_pct;
    QString error;
};

/// One coin of a Curve pool's composition.
struct CurveCoin {
    QString symbol;
    Amount balance;
    OptNum value; ///< in LiquidityMap::value_unit
    QString valuation;
    OptNum share_pct;
    OptNum deviation_pct;
};

/// Curve: price impact of swaps sized as a share of the pool's input coin.
struct Slippage {
    Token token_in;
    Token token_out;
    QVector<double> sizes_pct;
    QVector<Quote> quotes; ///< index-aligned with sizes_pct
    OptNum fee_pct;
    bool fee_dynamic = false;
};

struct LiquidityMap {
    QString protocol;
    QString id;
    Token token0;
    Token token1;
    QString model;
    OptNum price;
    OptNum price_inverse;
    OptNum range_pct; ///< unset = full range
    QVector<Bin> bins;
    QVector<Depth> depth;
    // model "curve_composition"
    QVector<CurveCoin> composition;
    OptNum balanced_share_pct;
    OptNum imbalance_pct;
    OptNum total_value;
    QString value_unit;
    Slippage slippage;
};

struct QuoteResult {
    Token token_in;
    Token token_out;
    std::optional<int> fee_pips;
    OptNum fee_pct; ///< Curve
    QVector<Quote> quotes;
};

struct AaveReserve {
    QString asset;
    QString symbol;
    QString name;
    Amount supplied;
    Amount borrowed;
    OptNum utilisation;
    OptNum supply_apy;
    OptNum borrow_apy;
    OptNum ltv_bps;
    OptNum liquidation_threshold_bps;
    QStringList flags; ///< machine names of the notable states ("frozen", "paused", …)
    QStringList errors;
};

struct MorphoMarket {
    QString id;
    QString loan_symbol;
    QString collateral_symbol; ///< empty = idle market
    OptNum lltv;
    Amount supplied;
    Amount borrowed;
    Amount liquidity;
    OptNum utilisation;
    OptNum supply_apy;
    OptNum borrow_apy;
    QStringList warnings;
    QStringList errors;
    bool abandoned = false; ///< full and unused: see the borrowers page
};

struct MorphoMarketPage {
    int total = 0;
    int offset = 0;
    QVector<MorphoMarket> markets;
};

struct MorphoVault {
    QString address;
    QString version;
    QString name;
    QString asset_symbol;
    Amount total_assets;
    OptNum fee;
    OptNum apy;
    OptNum net_apy;
    QStringList warnings;
    QStringList errors;
};

struct MorphoVaultPage {
    int total = 0;
    int offset = 0;
    QVector<MorphoVault> vaults;
};

struct AaveUserReserve {
    QString asset; ///< token address
    QString symbol;
    Amount supplied;
    Amount borrowed;
    bool collateral = false;
    OptNum supply_apy;
    OptNum borrow_apy;
    QStringList errors;
};

struct AaveAccount {
    OptNum collateral_usd;
    OptNum debt_usd;
    OptNum available_borrows_usd;
    OptNum health_factor; ///< unset = none reported (no debt)
    OptNum liquidation_threshold_bps;
    OptNum ltv_bps;
    bool has_debt = false;
    QVector<AaveUserReserve> reserves; ///< only those with a non-zero balance
};

struct MorphoPosition {
    QString market_id;
    QString loan_symbol;
    QString collateral_symbol;
    Amount supplied;
    Amount borrowed;
    Amount collateral;
    OptNum collateral_usd;
    OptNum health_factor;
    OptNum liquidation_price; ///< loan token per collateral token
    OptNum oracle_price;
    OptNum ltv;
    OptNum lltv;
    bool healthy = true;
    QStringList warnings;
    QStringList errors;
};

struct MorphoVaultPosition {
    QString vault;
    QString version;
    QString asset_symbol;
    Amount assets;
    QStringList errors;
};

struct MorphoAccount {
    QVector<MorphoPosition> markets; ///< only those with a non-zero balance
    QVector<MorphoVaultPosition> vaults;
    std::optional<int> searched_markets;
    std::optional<int> searched_vaults;
    QStringList notes; ///< what the search could not cover
};

/// One protocol's part of a wallet answer: either `error` or its account.
struct WalletSection {
    QString protocol;
    QString error;
    std::optional<AaveAccount> aave;
    std::optional<MorphoAccount> morpho;
};

struct Wallet {
    QString address;
    QVector<WalletSection> sections;
};

/// One Aave v4 spoke: a market of its own, with its own health factor per wallet.
struct AaveSpoke {
    QString address;
    QString name;
};

struct Borrower {
    QString user;
    QString market; ///< Morpho only
    QString spoke;  ///< Aave v4 only: the spoke's address ...
    QString spoke_name; ///< ... and its name
    OptNum health_factor;
    OptNum collateral_value; ///< Aave: USD; Morpho: in the market's loan token
    OptNum debt_value;
    bool bad_debt = false;
    // Morpho, from servers that describe the row's market; empty / unset from older ones.
    Token loan_token;
    Token collateral_token;
    OptNum lltv;
    OptNum debt_usd;        ///< unset without a price
    bool abandoned = false; ///< false also when the server does not know
};

/// What a live ranking says beside its rows: the server's positions brought to the head, and a sample
/// of them compared with the contracts.
struct LiveInfo {
    OptNum snapshot_block;
    OptNum refreshed;   ///< accounts read again for this answer
    OptNum unfinalized; ///< accounts read again if the block is dropped
    OptNum refresh_ms;
    OptNum checked; ///< accounts compared at this block
    int mismatches = 0;
    int unresolved = 0; ///< of those, still different after reading the position again
    QStringList mismatched; ///< the accounts' wallets
    OptNum checked_total; ///< since the first snapshot
    OptNum mismatches_total;
};

/// A ranking of debtors, or (202) the job that is still building it.
struct Borrowers {
    bool pending = false;
    qint64 job_id = 0;
    QString protocol;
    QString market;
    std::optional<LiveInfo> live; ///< unset: not a live answer (also from servers without the live view)
    OptNum index_block;
    OptNum debtors;
    OptNum matching;
    OptNum unreadable;
    QString unreadable_error;
    OptNum bad_debtors;
    QString filter_unit; ///< "usd" or "loan_token"
    OptNum min_debt;     ///< in that unit; unset when the server used its default in USD
    OptNum min_debt_usd;
    OptNum excluded;     ///< debts left out as too small
    OptNum excluded_bad_debt;
    OptNum excluded_unpriced;  ///< left out of a USD ranking: no price
    OptNum excluded_abandoned; ///< left out: their market is abandoned
    bool filter_default = true; ///< the server used its own least debt
    QVector<Borrower> rows;
};

struct Job {
    qint64 id = 0;
    QString state;
    OptNum done;
    OptNum total;
    QString error;
};

/// One hour or day of a pool's or a market's history. What the server does not have stays unset.
struct HistoryPoint {
    qint64 ts = 0; ///< start of the interval, unix seconds
    bool partial = false;
    // Pools: price in token1 per token0 (unset without swaps) and what was traded.
    OptNum open;
    OptNum high;
    OptNum low;
    OptNum close;
    OptNum volume0;
    OptNum volume1;
    // Lending.
    OptNum supply_apy;
    OptNum borrow_apy;
    OptNum utilisation;
};

/// A history answer, or (202) the job that is still collecting it.
struct History {
    bool pending = false;
    qint64 job_id = 0;
    QString interval; ///< "1h" or "1d"
    bool state_complete = true;
    QStringList notes;
    Token token0; ///< pools
    Token token1;
    QVector<HistoryPoint> points;
};

/// What the server has of one borrower index (from /indexes, no chain read).
struct BorrowerIndex {
    bool exists = false;          ///< a checkpoint: something was built
    double blocks_covered = 0;
    double start_block = 0;
    double finalized_block = 0;   ///< from /head; 0 until asked
    bool building = false;        ///< a server job is at it now

    /// Reading the ranking is then an ordinary refresh, not a scan of the chain's history
    /// (the last tenth, as the Python connector counts it).
    bool ready() const {
        const double total = finalized_block - start_block + 1;
        return exists && total > 0 && blocks_covered * 10 >= total * 9;
    }
};

} // namespace fincept::services::defi
