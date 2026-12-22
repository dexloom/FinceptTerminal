// src/screens/defi/DefiPoolsTab.cpp
#include "screens/defi/DefiPoolsTab.h"
#include "ui/theme/Theme.h"

#include "screens/defi/DefiCurveChart.h"
#include "screens/defi/DefiHistoryPanel.h"
#include "screens/defi/DefiLiquidityChart.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

using namespace fincept::services::defi;

namespace {

struct DefiCommonToken {
    const char* symbol;
    const char* address;
};
// Ethereum mainnet. ETH is the zero address as v4 spells it; the server matches
// Curve's spelling of it too.
constexpr DefiCommonToken kDefiMainnetTokens[] = {
    {"WETH", "0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2"},
    {"USDC", "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48"},
    {"USDT", "0xdac17f958d2ee523a2206206994597c13d831ec7"},
    {"DAI", "0x6b175474e89094c44da98b954eedeac495271d0f"},
    {"WBTC", "0x2260fac5e5542a773aa44fbcfedf7c193bc2c599"},
    {"cbBTC", "0xcbb7c0000ab88b473b1f5afd9ef808440eed33bf"},
    {"wstETH", "0x7f39c581f595b53c5cb19bd0b3f8da6c935e2ca0"},
    {"ETH", "0x0000000000000000000000000000000000000000"},
};
constexpr DefiCommonToken kDefiArbitrumTokens[] = {
    {"WETH", "0x82af49447d8a07e3bd95bd0d56f35241523fbab1"},
    {"USDC", "0xaf88d065e77c8cc2239327c5edb3a432268e5831"},
    {"ETH", "0x0000000000000000000000000000000000000000"},
};
constexpr DefiCommonToken kDefiBaseTokens[] = {
    {"WETH", "0x4200000000000000000000000000000000000006"},
    {"USDC", "0x833589fcd6edb6e08f4c7c32d4f71b54bda02913"},
    {"ETH", "0x0000000000000000000000000000000000000000"},
};
constexpr DefiCommonToken kDefiBscTokens[] = {
    {"WBNB", "0xbb4cdb9cbd36b01bd1cbaebf2de08d9173bc095c"},
    {"USDT", "0x55d398326f99059ff775485246999027b3197955"},
    {"USDC", "0x8ac76a51cc950d9822d68b83fe1ad97b32cd580d"},
};

QString defi_protocol_name(const QString& protocol) {
    if (protocol == QLatin1String("uniswap_v2"))
        return QStringLiteral("Uniswap v2");
    if (protocol == QLatin1String("uniswap_v3"))
        return QStringLiteral("Uniswap v3");
    if (protocol == QLatin1String("uniswap_v4"))
        return QStringLiteral("Uniswap v4");
    if (protocol == QLatin1String("curve"))
        return QStringLiteral("Curve");
    return protocol;
}

QString defi_pair(const Pool& pool) {
    QStringList symbols;
    for (const Token& t : pool.tokens)
        symbols << (t.symbol.isEmpty() ? t.address.left(8) : t.symbol);
    const QString pair = symbols.join(QStringLiteral(" / "));
    return pool.name.isEmpty() ? pair : pool.name + QStringLiteral(" · ") + pair;
}

/// A dynamic Curve fee is marked "~": it moves with the pool's balance.
QString defi_fee(const Pool& pool) {
    if (pool.protocol != QLatin1String("curve"))
        return format_fee(pool.fee_pips);
    if (!pool.fee_pct)
        return dash();
    return format_percent(*pool.fee_pct / 100.0) + (pool.fee_dynamic ? QStringLiteral(" ~") : QString());
}

QString defi_short_id(const QString& id) {
    return id.size() > 14 ? id.left(8) + QStringLiteral("…") + id.right(4) : id;
}

} // namespace

DefiPoolsTab::DefiPoolsTab(const DefiContext& context, QWidget* parent) : QWidget(parent), context_(context) {
    service_ = new DefiService(context_.config, this);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(8);
    layout->addWidget(build_query_row());

    input_error_ = defi_label({}, "defiError", this);
    input_error_->hide();
    layout->addWidget(input_error_);

    auto* info = new QHBoxLayout;
    stamp_ = defi_label({}, "defiStamp", this);
    notes_ = defi_label({}, "defiStamp", this);
    notes_->setWordWrap(true);
    direction_ = new QPushButton(this);
    direction_->setToolTip(tr("Switch the direction prices are quoted in"));
    direction_->hide();
    connect(direction_, &QPushButton::clicked, this, [this]() { set_inverted(!inverted_); });
    info->addWidget(stamp_);
    info->addSpacing(12);
    info->addWidget(notes_, 1);
    more_v4_ = new QPushButton(tr("LOAD MORE V4"), this);
    more_v4_->hide();
    connect(more_v4_, &QPushButton::clicked, this, &DefiPoolsTab::load_more_v4);
    info->addWidget(more_v4_);
    info->addWidget(direction_);
    layout->addLayout(info);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->setChildrenCollapsible(false);

    table_ = defi_table({tr("Protocol"), tr("Pair"), tr("Fee"), tr("Price"), tr("Balance 0"), tr("Balance 1"),
                         tr("Active liquidity"), tr("Status"), tr("Pool")});
    // Long Curve names must not push the figures off screen.
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    table_->horizontalHeader()->resizeSection(1, 230);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &DefiPoolsTab::on_row_selected);
    table_->horizontalHeader()->setSectionResizeMode(7, QHeaderView::Interactive);
    table_->setColumnWidth(7, 190); // long warnings are read from the tooltip
    pools_pane_ = new DefiStatePane(table_, context_, splitter);
    splitter->addWidget(pools_pane_);
    splitter->addWidget(build_detail());
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 5);
    splitter->setSizes({220, 600});
    layout->addWidget(splitter, 1);

    reset(context_.chain);
}

QWidget* DefiPoolsTab::build_query_row() {
    auto* row = new QWidget(this);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    token_a_ = new QComboBox(row);
    token_b_ = new QComboBox(row);
    for (QComboBox* combo : {token_a_, token_b_}) {
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        combo->setMinimumContentsLength(14);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        connect(combo->lineEdit(), &QLineEdit::returnPressed, this, &DefiPoolsTab::on_find);
    }
    token_a_->setAccessibleName(tr("First token"));
    token_b_->setAccessibleName(tr("Second token"));
    auto* find = new QPushButton(tr("FIND POOLS"), row);
    find->setObjectName(QStringLiteral("defiPrimary"));
    connect(find, &QPushButton::clicked, this, &DefiPoolsTab::on_find);

    pool_id_ = new QLineEdit(row);
    pool_id_->setPlaceholderText(tr("or paste a pool address / v4 pool id"));
    connect(pool_id_, &QLineEdit::returnPressed, this, &DefiPoolsTab::on_open);
    auto* open = new QPushButton(tr("OPEN POOL"), row);
    connect(open, &QPushButton::clicked, this, &DefiPoolsTab::on_open);

    h->addWidget(defi_label(tr("Pair"), "defiStamp", row));
    h->addWidget(token_a_);
    h->addWidget(token_b_);
    h->addWidget(find);
    h->addSpacing(18);
    h->addWidget(pool_id_, 1);
    h->addWidget(open);
    return row;
}

QWidget* DefiPoolsTab::build_detail() {
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    detail_ = new QWidget(scroll);
    detail_->setObjectName(QStringLiteral("defiPanel"));
    auto* v = new QVBoxLayout(detail_);
    v->setContentsMargins(8, 8, 8, 8);

    pool_title_ = defi_label({}, "defiHeading", detail_);
    pool_title_->setWordWrap(true);
    pool_title_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pool_warnings_ = defi_label({}, "defiWarn", detail_);
    pool_warnings_->setWordWrap(true);
    unsupported_ = defi_label({}, "defiWarn", detail_);
    unsupported_->setWordWrap(true);
    v->addWidget(pool_title_);
    v->addWidget(pool_warnings_);
    v->addWidget(unsupported_);

    supported_box_ = new QWidget(detail_);
    auto* box = new QVBoxLayout(supported_box_);
    box->setContentsMargins(0, 0, 0, 0);

    auto* views = new QHBoxLayout;
    map_view_ = new QPushButton(tr("LIQUIDITY MAP"), supported_box_);
    history_view_ = new QPushButton(tr("HISTORY"), supported_box_);
    for (QPushButton* button : {map_view_, history_view_}) {
        button->setCheckable(true);
        button->setAutoExclusive(true);
        views->addWidget(button);
    }
    map_view_->setChecked(true);
    views->addStretch();
    connect(map_view_, &QPushButton::clicked, this, [this]() { show_history(false); });
    connect(history_view_, &QPushButton::clicked, this, [this]() { show_history(true); });
    box->addLayout(views);

    map_box_ = new QWidget(supported_box_);
    auto* map_layout = new QVBoxLayout(map_box_);
    map_layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    range_box_ = new QWidget(supported_box_);
    auto* range_row = new QHBoxLayout(range_box_);
    range_row->setContentsMargins(0, 0, 0, 0);
    ranges_ = new QButtonGroup(this);
    const std::pair<QString, QString> ranges[] = {{QStringLiteral("5"), tr("±5%")},
                                                  {QStringLiteral("20"), tr("±20%")},
                                                  {QStringLiteral("50"), tr("±50%")},
                                                  {QStringLiteral("full"), tr("FULL")}};
    for (const auto& [value, text] : ranges) {
        auto* button = new QPushButton(text, range_box_);
        button->setCheckable(true);
        button->setChecked(value == range_);
        button->setProperty("defiRange", value);
        ranges_->addButton(button);
        connect(button, &QPushButton::clicked, this, [this, value]() { set_range(value); });
        range_row->addWidget(button);
    }
    bar->addWidget(range_box_);
    ladder_box_ = new QWidget(supported_box_);
    auto* ladder_row = new QHBoxLayout(ladder_box_);
    ladder_row->setContentsMargins(0, 0, 0, 0);
    ladder_in_ = new QComboBox(ladder_box_);
    ladder_out_ = new QComboBox(ladder_box_);
    ladder_row->addWidget(defi_label(tr("Slippage swapping"), "defiStamp", ladder_box_));
    ladder_row->addWidget(ladder_in_);
    ladder_row->addWidget(defi_label(tr("for"), "defiStamp", ladder_box_));
    ladder_row->addWidget(ladder_out_);
    for (QComboBox* combo : {ladder_in_, ladder_out_}) {
        combo->setMinimumContentsLength(8);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        connect(combo, &QComboBox::activated, this, [this]() { load_liquidity(); });
    }
    bar->addWidget(ladder_box_);
    bar->addStretch();
    map_stamp_ = defi_label({}, "defiStamp", supported_box_);
    bar->addWidget(map_stamp_);
    map_layout->addLayout(bar);

    chart_stack_ = new QStackedWidget;
    chart_ = new DefiLiquidityChart;
    curve_chart_ = new DefiCurveChart;
    chart_stack_->addWidget(chart_);
    chart_stack_->addWidget(curve_chart_);
    map_pane_ = new DefiStatePane(chart_stack_, context_, supported_box_);
    map_pane_->setMinimumHeight(330);
    map_layout->addWidget(map_pane_, 1);
    depth_ = defi_label({}, "defiText", supported_box_);
    depth_->setWordWrap(true);
    map_layout->addWidget(depth_);
    map_note_ = defi_label({}, "defiStamp", supported_box_);
    map_note_->setWordWrap(true);
    map_layout->addWidget(map_note_);
    box->addWidget(map_box_, 1);
    history_ = new DefiHistoryPanel(context_, DefiHistoryPanel::Pool, supported_box_);
    history_->hide();
    box->addWidget(history_, 1);

    box->addWidget(defi_label(tr("QUOTE"), "defiSection", supported_box_));
    auto* quote = new QHBoxLayout;
    amount_ = new QLineEdit(supported_box_);
    amount_->setPlaceholderText(tr("Amount in"));
    amount_->setMaximumWidth(220);
    quote_in_ = new QComboBox(supported_box_);
    quote_out_ = new QComboBox(supported_box_);
    for (QComboBox* combo : {quote_in_, quote_out_}) {
        combo->setMinimumContentsLength(8);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        connect(combo, &QComboBox::activated, this, [this]() { clear_quote(); });
    }
    auto* ask = new QPushButton(tr("GET QUOTE"), supported_box_);
    connect(ask, &QPushButton::clicked, this, [this]() { request_quote(amount_->text()); });
    connect(amount_, &QLineEdit::returnPressed, this, [this]() { request_quote(amount_->text()); });
    // An edited amount no longer matches the figures below it.
    connect(amount_, &QLineEdit::textEdited, this, [this]() { clear_quote(); });
    quote->addWidget(amount_);
    quote->addWidget(quote_in_);
    quote->addWidget(defi_label(tr("for"), "defiStamp", supported_box_));
    quote->addWidget(quote_out_);
    quote->addWidget(ask);
    quote->addStretch();
    quote_stamp_ = defi_label({}, "defiStamp", supported_box_);
    quote->addWidget(quote_stamp_);
    box->addLayout(quote);
    quote_result_ = defi_label({}, "defiText", supported_box_);
    quote_result_->setWordWrap(true);
    quote_result_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addWidget(quote_result_);

    v->addWidget(supported_box_, 1);
    v->addStretch();
    scroll->setWidget(detail_);
    detail_scroll_ = scroll;
    scroll->setVisible(false); // no pool chosen: the list gets the whole height
    return scroll;
}

void DefiPoolsTab::fill_tokens(QComboBox* combo) const {
    combo->clear();
    const auto add = [combo](const auto& tokens) {
        for (const auto& token : tokens)
            combo->addItem(QLatin1String(token.symbol), QLatin1String(token.address));
    };
    switch (context_.chain) {
        case 1:
            add(kDefiMainnetTokens);
            break;
        case 56:
            add(kDefiBscTokens);
            break;
        case 8453:
            add(kDefiBaseTokens);
            break;
        case 42161:
            add(kDefiArbitrumTokens);
            break;
        default:
            break; // another chain: tokens by address
    }
    combo->lineEdit()->setPlaceholderText(tr("Token or 0x address"));
}

QString DefiPoolsTab::token_address(const QComboBox* combo) const {
    const QString text = combo->currentText().trimmed();
    const int index = combo->findText(text, Qt::MatchFixedString);
    if (index >= 0)
        return combo->itemData(index).toString();
    return is_address(text) ? text : QString();
}

void DefiPoolsTab::set_token_texts(const QString& a, const QString& b) {
    token_a_->setCurrentText(a);
    token_b_->setCurrentText(b);
}

void DefiPoolsTab::reset(int chain) {
    if (chain != context_.chain) {
        // A pool id and an amount belong to the network they were typed for.
        pool_id_->clear();
        amount_->clear();
    }
    context_.chain = chain;
    service_->cancel(DefiService::Slot::Pools);
    service_->cancel(DefiService::Slot::Liquidity);
    service_->cancel(DefiService::Slot::Quote);
    const QString a = token_a_->currentText(), b = token_b_->currentText();
    fill_tokens(token_a_);
    fill_tokens(token_b_);
    // A symbol the new chain does not list gives way to that chain's usual pair.
    const auto usable = [](const QComboBox* combo, const QString& text) {
        return !text.isEmpty() && (is_address(text) || combo->count() == 0 ||
                                   combo->findText(text, Qt::MatchFixedString) >= 0);
    };
    const bool bsc = chain == 56;
    set_token_texts(usable(token_a_, a) ? a : (bsc ? QStringLiteral("WBNB") : QStringLiteral("WETH")),
                    usable(token_b_, b) ? b : (bsc ? QStringLiteral("USDT") : QStringLiteral("USDC")));
    pools_ = {};
    selected_id_.clear();
    stamp_->clear();
    notes_->clear();
    input_error_->hide();
    direction_->hide();
    more_v4_->hide();
    pair_a_.clear();
    pair_b_.clear();
    service_->cancel(DefiService::Slot::MorePools);
    history_->set_subject(chain, QString());
    detail_scroll_->setVisible(false);
    detail_->setVisible(false);
    pools_pane_->show_empty(tr("No pools loaded"),
                            tr("Pick a pair and press FIND POOLS, or paste a pool address and press OPEN POOL."));
}

void DefiPoolsTab::on_find() {
    const QString a = token_address(token_a_);
    const QString b = token_address(token_b_);
    if (a.isEmpty() || b.isEmpty() || a.compare(b, Qt::CaseInsensitive) == 0) {
        input_error_->setText(tr("Choose two different tokens: a listed symbol or a 0x address of 40 hex digits."));
        input_error_->show();
        return;
    }
    find_pools(a, b);
}

void DefiPoolsTab::on_open() {
    const QString id = pool_id_->text().trimmed();
    if (!is_pool_id(id)) {
        input_error_->setText(tr("A pool address has 40 hex digits after 0x; a v4 pool id has 64."));
        input_error_->show();
        return;
    }
    open_pool(id);
}

void DefiPoolsTab::find_pools(const QString& token_a, const QString& token_b) {
    load_pools([this, token_a, token_b]() {
        pair_a_ = token_a;
        pair_b_ = token_b;
        service_->fetch_pools(context_.chain, token_a, token_b,
                              [this](const DefiReply<PoolList>& r) { show_pools(r); });
    });
}

void DefiPoolsTab::open_pool(const QString& id) {
    pool_id_->setText(id);
    load_pools([this, id]() {
        pair_a_.clear();
        pair_b_.clear();
        service_->fetch_pool(context_.chain, id, [this](const DefiReply<PoolList>& r) { show_pools(r); });
    });
}

void DefiPoolsTab::load_pools(std::function<void()> request) {
    // What was selected belongs to the previous question.
    service_->cancel(DefiService::Slot::Liquidity);
    service_->cancel(DefiService::Slot::Quote);
    service_->cancel(DefiService::Slot::MorePools);
    history_->set_subject(context_.chain, QString());
    more_v4_->hide();
    selected_id_.clear();
    pools_ = {};
    input_error_->hide();
    stamp_->clear();
    notes_->clear();
    direction_->hide();
    detail_scroll_->setVisible(false);
    detail_->setVisible(false);
    pools_pane_->show_loading(tr("Looking for pools…"));
    retry_pools_ = [this, request]() { load_pools(request); };
    request();
}

void DefiPoolsTab::show_pools(const DefiReply<PoolList>& reply) {
    if (!reply.ok) {
        pools_pane_->show_error(reply.error, retry_pools_);
        return;
    }
    pools_ = reply.data;
    sort_pools(pools_.pools);
    stamp_->setText(defi_stamp_text(reply.envelope));

    v4_next_ = pools_.v4_offset + pools_.v4_returned;
    update_notes();

    if (pools_.pools.isEmpty()) {
        pools_pane_->show_empty(tr("No pools found"), notes_->text().isEmpty()
                                                          ? tr("The server knows no pool for this pair.")
                                                          : notes_->text());
        return;
    }
    // Quote in the direction that reads as a number above one.
    for (const Pool& pool : std::as_const(pools_.pools)) {
        if (pool.price && *pool.price > 0 && !pool_is_empty(pool)) {
            inverted_ = *pool.price < 1;
            break;
        }
    }
    update_direction_button();
    fill_table();
    pools_pane_->show_content();
    select_pool(pools_.pools.first().id);
}

void DefiPoolsTab::update_notes() {
    QStringList notes;
    for (const QString& error : std::as_const(pools_.errors))
        notes << tr("⚠ Not searched: %1").arg(defi_plain_reason(error) == error
                                                   ? error
                                                   : error.section(QLatin1Char(':'), 0, 0) + QStringLiteral(": ") +
                                                         defi_plain_reason(error));
    const auto shown = [this](const QString& protocol) {
        return std::count_if(pools_.pools.cbegin(), pools_.pools.cend(),
                             [&protocol](const Pool& p) { return p.protocol == protocol; });
    };
    const auto curve_shown = shown(QStringLiteral("curve"));
    if (pools_.curve_total && *pools_.curve_total > curve_shown)
        notes << tr("Curve: the %1 deepest of %2 pools.").arg(curve_shown).arg(*pools_.curve_total);
    const bool more = pools_.v4_total && !pair_a_.isEmpty() && v4_next_ < *pools_.v4_total;
    if (more) {
        const QString count = tr("Uniswap v4: %1 of %2 shown").arg(shown(QStringLiteral("uniswap_v4")))
                                  .arg(*pools_.v4_total);
        notes << (pools_.v4_empty && *pools_.v4_empty > 0
                      ? count + QLatin1Char(' ') + tr("(%1 are empty).").arg(*pools_.v4_empty)
                      : count + QLatin1Char('.'));
    }
    if (!pools_.v4_complete)
        notes << tr("Uniswap v4: the server has no full pool list for this network, so some pools may be missing.");
    notes_->setText(notes.join(QStringLiteral("  ")));
    // The server's own words, for whoever runs it.
    notes_->setToolTip(pools_.v4_complete ? QString() : pools_.v4_note);
    more_v4_->setVisible(more);
    more_v4_->setEnabled(true);
}

void DefiPoolsTab::load_more_v4() {
    if (!pools_.v4_total || pair_a_.isEmpty() || v4_next_ >= *pools_.v4_total)
        return;
    more_v4_->setEnabled(false);
    constexpr int page = 20;
    service_->fetch_v4_page(context_.chain, pair_a_, pair_b_, v4_next_, page, [this](const DefiReply<PoolList>& r) {
        if (!r.ok) {
            // The rows already shown stay; the page can be asked for again.
            notes_->setText(defi_error_text(r.error));
            more_v4_->setEnabled(true);
            return;
        }
        for (const Pool& pool : r.data.pools) {
            const bool known = std::any_of(pools_.pools.cbegin(), pools_.pools.cend(),
                                           [&pool](const Pool& p) { return p.id == pool.id; });
            if (!known)
                pools_.pools << pool;
        }
        // An empty page ends the list, whatever the total says.
        v4_next_ = r.data.v4_returned > 0 ? v4_next_ + r.data.v4_returned : pools_.v4_total.value_or(0);
        sort_pools(pools_.pools);
        const QString selected = selected_id_;
        fill_table();
        // The selection is the same pool: its map and history are not asked for again.
        const QSignalBlocker block(table_);
        select_pool(selected);
        update_notes();
    });
}

const Pool* DefiPoolsTab::two_token_pool() const {
    for (const Pool& pool : pools_.pools) {
        if (pool.protocol.startsWith(QLatin1String("uniswap")) && pool.tokens.size() == 2)
            return &pool;
    }
    return nullptr;
}

void DefiPoolsTab::fill_table() {
    const QSignalBlocker block(table_);
    // The pair's two symbols: a Uniswap pool's own, else the coins a Curve pool was matched on.
    QString symbol0, symbol1;
    if (const Pool* pool = two_token_pool()) {
        symbol0 = pool->tokens[0].symbol;
        symbol1 = pool->tokens[1].symbol;
    } else {
        for (const Pool& p : std::as_const(pools_.pools)) {
            if (!p.pair_index0 || !p.pair_index1)
                continue;
            const auto& coins = p.pair_underlying ? p.underlying : p.tokens;
            symbol0 = coins.value(*p.pair_index0).symbol;
            symbol1 = coins.value(*p.pair_index1).symbol;
            break;
        }
    }
    const bool named = !symbol0.isEmpty() && !symbol1.isEmpty();
    table_->horizontalHeaderItem(3)->setText(
        two_token_pool() ? tr("Price (%1)").arg(price_unit(symbol0, symbol1, inverted_)) : tr("Price"));
    table_->horizontalHeaderItem(4)->setText(named ? tr("%1 held").arg(symbol0) : tr("Balance 0"));
    table_->horizontalHeaderItem(5)->setText(named ? tr("%1 held").arg(symbol1) : tr("Balance 1"));
    for (int column : {4, 5}) {
        table_->horizontalHeaderItem(column)->setToolTip(
            tr("What the pool's contract holds. Uncollected fees are part of it, so it is more than the liquidity."));
    }

    const Pool* reference = price_reference(pools_.pools);
    defi_begin_fill(table_, static_cast<int>(pools_.pools.size()));
    int row = 0;
    for (const Pool& pool : std::as_const(pools_.pools)) {
        const bool empty = pool_is_empty(pool);
        const bool curve = pool.protocol == QLatin1String("curve");
        // An empty pool's price is whatever it was left at: not a price.
        const OptNum price = empty ? std::nullopt : directed_price(pool.price, pool.price_inverse, inverted_);
        OptNum balance0 = pool.balances.value(0).amount;
        OptNum balance1 = pool.balances.value(1).amount;
        if (curve) {
            // Only the matched coins belong under these headers; underlying balances are not sent.
            const bool matched = pool.pair_index0 && pool.pair_index1 && !pool.pair_underlying;
            balance0 = matched ? pool.balances.value(*pool.pair_index0).amount : std::nullopt;
            balance1 = matched ? pool.balances.value(*pool.pair_index1).amount : std::nullopt;
        }
        QString status = tr("active");
        if (!protocol_supported(pool.protocol))
            status = tr("not supported by this version");
        else if (empty)
            status = tr("empty");
        else if (!pool.warnings.isEmpty())
            status = QStringLiteral("⚠ ") + pool.warnings.join(QStringLiteral(", "));
        const OptNum depth = pool_depth(pool);
        // A thin or stale pool can quote a price far from the market: say so, on the price and in the status.
        const OptNum off = reference ? price_deviation(pool, *reference, inverted_) : std::nullopt;
        const bool far = off && std::fabs(*off) > kPriceDeviationLimit;
        QString off_text;
        if (far) {
            const QString percent = (*off > 0 ? QStringLiteral("+") : QString()) + QString::number(*off * 100.0, 'f', 0);
            off_text = tr("Price %1% away from the deepest pool of this list").arg(percent);
            status = QStringLiteral("⚠ ") + tr("price %1% off").arg(percent) +
                     (pool.warnings.isEmpty() ? QString() : QStringLiteral(", ") + pool.warnings.join(QStringLiteral(", ")));
        }

        auto* protocol = defi_text_item(defi_protocol_name(pool.protocol));
        protocol->setData(Qt::UserRole, pool.id);
        table_->setItem(row, 0, protocol);
        table_->setItem(row, 1, defi_text_item(defi_pair(pool)));
        table_->setItem(row, 2,
                        defi_number_item(defi_fee(pool),
                                         pool.fee_pips ? OptNum(*pool.fee_pips / 10000.0) : pool.fee_pct));
        auto* price_item = defi_number_item(format_price(price), price);
        if (far) {
            price_item->setText(QStringLiteral("⚠ ") + price_item->text());
            price_item->setForeground(QColor(ui::colors::WARNING()));
            price_item->setToolTip(off_text);
        }
        table_->setItem(row, 3, price_item);
        table_->setItem(row, 4, defi_number_item(format_compact(balance0), balance0));
        table_->setItem(row, 5, defi_number_item(format_compact(balance1), balance1));
        auto* liquidity = defi_number_item(depth ? QString::number(*depth, 'e', 2) : dash(), depth);
        liquidity->setToolTip(tr("Liquidity at the current price (Uniswap L); comparable between pools of one pair"));
        table_->setItem(row, 6, liquidity);
        auto* status_item = defi_text_item(status);
        status_item->setToolTip(status);
        if (far)
            status_item->setForeground(QColor(ui::colors::WARNING()));
        table_->setItem(row, 7, status_item);
        auto* id = defi_text_item(defi_short_id(pool.id));
        id->setToolTip(pool.id);
        table_->setItem(row, 8, id);
        ++row;
    }
    defi_end_fill(table_);
    // A list of Curve pools alone may have nothing for some columns (their coins are in the composition
    // below): a column of dashes is dropped.
    const bool only_curve = std::all_of(pools_.pools.cbegin(), pools_.pools.cend(),
                                        [](const Pool& p) { return p.protocol == QLatin1String("curve"); });
    for (int column : {3, 4, 5, 6}) {
        bool has_value = false;
        for (int i = 0; i < table_->rowCount(); ++i)
            has_value = has_value || table_->item(i, column)->text() != dash();
        table_->setColumnHidden(column, only_curve && !has_value);
    }
    for (int i = 0; i < table_->rowCount(); ++i) {
        if (table_->item(i, 0)->data(Qt::UserRole).toString() == selected_id_)
            table_->selectRow(i);
    }
}

void DefiPoolsTab::update_direction_button() {
    const Pool* pair = two_token_pool();
    direction_->setVisible(pair != nullptr);
    if (pair) {
        direction_->setText(tr("Price in %1  ⇄")
                                .arg(price_unit(pair->tokens[0].symbol, pair->tokens[1].symbol, inverted_)));
    }
}

void DefiPoolsTab::set_inverted(bool inverted) {
    inverted_ = inverted;
    update_direction_button();
    fill_table();
    chart_->set_inverted(inverted_);
    history_->set_inverted(inverted_);
    render_depth();
}

const Pool* DefiPoolsTab::selected_pool() const {
    for (const Pool& pool : pools_.pools) {
        if (pool.id == selected_id_)
            return &pool;
    }
    return nullptr;
}

bool DefiPoolsTab::is_curve() const {
    const Pool* pool = selected_pool();
    return pool && pool->protocol == QLatin1String("curve");
}

void DefiPoolsTab::on_row_selected() {
    const auto rows = table_->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return;
    const QString id = table_->item(rows.first().row(), 0)->data(Qt::UserRole).toString();
    if (id != selected_id_) {
        selected_id_ = id;
        if (const Pool* pool = selected_pool())
            show_pool(*pool);
    }
}

void DefiPoolsTab::select_pool(const QString& id) {
    for (int row = 0; row < table_->rowCount(); ++row) {
        if (table_->item(row, 0)->data(Qt::UserRole).toString() == id) {
            table_->selectRow(row);
            return;
        }
    }
}

void DefiPoolsTab::show_pool(const Pool& pool) {
    service_->cancel(DefiService::Slot::Liquidity);
    service_->cancel(DefiService::Slot::Quote);
    detail_scroll_->setVisible(true);
    detail_->setVisible(true);
    pool_title_->setText(tr("%1 · %2 · fee %3 · %4")
                             .arg(defi_protocol_name(pool.protocol), defi_pair(pool), defi_fee(pool), pool.id));
    QStringList warnings = pool.warnings;
    if (pool_is_empty(pool))
        warnings.prepend(tr("This pool is empty: it has no liquidity and no meaningful price."));
    pool_warnings_->setText(warnings.join(QLatin1Char('\n')));
    pool_warnings_->setVisible(!warnings.isEmpty());

    const bool curve = pool.protocol == QLatin1String("curve");
    const bool supported =
        protocol_supported(pool.protocol) && (curve ? pool.tokens.size() >= 2 : pool.tokens.size() == 2);
    unsupported_->setVisible(!supported);
    unsupported_->setText(tr("%1 pools are not supported by this version: no liquidity map or quote.")
                              .arg(defi_protocol_name(pool.protocol)));
    supported_box_->setVisible(supported);
    if (!supported)
        return;

    map_view_->setText(curve ? tr("COMPOSITION AND SLIPPAGE") : tr("LIQUIDITY MAP"));
    range_box_->setVisible(!curve);
    ladder_box_->setVisible(curve);
    chart_stack_->setCurrentWidget(curve ? static_cast<QWidget*>(curve_chart_) : chart_);
    fill_coins(pool);
    clear_quote();
    load_liquidity();
    set_history_subject(pool);
}

void DefiPoolsTab::set_history_subject(const Pool& pool) {
    if (pool.protocol == QLatin1String("curve")) {
        history_->set_unavailable(tr("No history for Curve pools"),
                                  tr("Price and volume history is offered for Uniswap pools only."));
        return;
    }
    history_->set_inverted(inverted_);
    history_->set_subject(context_.chain, QStringLiteral("pools/") + pool.id);
}

void DefiPoolsTab::show_history(bool history) {
    (history ? history_view_ : map_view_)->setChecked(true);
    map_box_->setVisible(!history);
    history_->setVisible(history);
}

void DefiPoolsTab::fill_coins(const Pool& pool) {
    for (QComboBox* combo : {quote_in_, quote_out_, ladder_in_, ladder_out_})
        combo->clear();
    // Item data: the index into coins, then underlying coins.
    const int coins = static_cast<int>(pool.tokens.size());
    for (int i = 0; i < coins; ++i) {
        for (QComboBox* combo : {quote_in_, quote_out_, ladder_in_, ladder_out_})
            combo->addItem(pool.tokens[i].symbol, i);
    }
    // Quotes can also swap the underlying coins; the slippage ladder cannot.
    for (int i = 0; i < pool.underlying.size(); ++i) {
        for (QComboBox* combo : {quote_in_, quote_out_})
            combo->addItem(tr("%1 (underlying)").arg(pool.underlying[i].symbol), coins + i);
    }
    const bool matched = pool.pair_index0 && pool.pair_index1;
    const int offset = matched && pool.pair_underlying ? coins : 0;
    quote_in_->setCurrentIndex(matched ? offset + *pool.pair_index0 : 0);
    quote_out_->setCurrentIndex(matched ? offset + *pool.pair_index1 : 1);
    const bool ladder_pair = matched && !pool.pair_underlying;
    ladder_in_->setCurrentIndex(ladder_pair ? *pool.pair_index0 : 0);
    ladder_out_->setCurrentIndex(ladder_pair ? *pool.pair_index1 : 1);
}

void DefiPoolsTab::set_range(const QString& range) {
    range_ = range;
    const auto buttons = ranges_->buttons();
    for (QAbstractButton* button : buttons)
        button->setChecked(button->property("defiRange").toString() == range_);
    if (selected_pool() && !is_curve() && protocol_supported(selected_pool()->protocol))
        load_liquidity();
}

void DefiPoolsTab::load_liquidity() {
    const Pool* pool = selected_pool();
    if (!pool)
        return;
    service_->cancel(DefiService::Slot::Liquidity);
    map_stamp_->clear();
    depth_map_.reset();
    depth_->clear();
    depth_->setToolTip(QString());
    map_note_->clear();
    const auto done = [this](const DefiReply<LiquidityMap>& r) {
        if (!r.ok) {
            map_pane_->show_error(r.error, [this]() { load_liquidity(); });
            return;
        }
        map_stamp_->setText(defi_stamp_text(r.envelope));
        show_liquidity(r.data);
    };
    if (is_curve()) {
        const Token in = pool->tokens.value(ladder_in_->currentIndex());
        const Token out = pool->tokens.value(ladder_out_->currentIndex());
        if (in.address == out.address) {
            map_pane_->show_empty(tr("Choose two different coins"), tr("The ladder swaps one coin for another."));
            return;
        }
        map_pane_->show_loading(tr("Reading the pool…"));
        service_->fetch_curve_liquidity(context_.chain, pool->id, in.address, out.address, done);
        return;
    }
    map_pane_->show_loading(tr("Reading liquidity…"));
    // The full range needs fine steps: nearly all of it is empty.
    const int bins = range_ == QLatin1String("full") ? 1000 : 80;
    service_->fetch_liquidity(context_.chain, pool->id, range_, bins, done);
}

void DefiPoolsTab::show_liquidity(const LiquidityMap& map) {
    const bool curve_model = map.model == QLatin1String("curve_composition");
    if (!liquidity_model_supported(map.model) || curve_model != is_curve()) {
        map_pane_->show_empty(tr("Not supported by this version"),
                              tr("This version cannot draw the \"%1\" liquidity model.").arg(map.model));
        return;
    }
    if (curve_model) {
        show_curve(map);
        return;
    }
    chart_->set_map(map, inverted_);
    map_pane_->show_content();
    depth_map_ = map;
    render_depth();
    map_note_->setText(tr("The bars show liquidity only. The pool's token balances also hold uncollected fees, so "
                          "the bars do not add up to them."));
}

void DefiPoolsTab::render_depth() {
    if (!depth_map_)
        return;
    const LiquidityMap& map = *depth_map_;
    const auto percent = [](double v) { return QString::number(v, 'g', 3); };
    QStringList lines;
    for (const Depth& d : map.depth) {
        const DepthSides s = depth_sides(d.pct, inverted_);
        const auto held = [&map](int token, const Depth& depth) {
            const Amount& amount = token == 0 ? depth.amount0 : depth.amount1;
            return format_compact(amount.amount) + QLatin1Char(' ') + (token == 0 ? map.token0 : map.token1).symbol;
        };
        lines << tr("Within %1% below the price: %2 · within %3% above: %4")
                     .arg(percent(s.below_pct), held(s.below_token, d), percent(s.above_pct), held(s.above_token, d));
    }
    depth_->setText(lines.join(QLatin1Char('\n')));
    depth_->setToolTip(tr("What the pool's liquidity holds between the current price (%1) and that far from it")
                           .arg(price_unit(map.token0.symbol, map.token1.symbol, inverted_)));
}

void DefiPoolsTab::show_curve(const LiquidityMap& map) {
    curve_chart_->set_map(map);
    map_pane_->show_content();
    const QString unit = map.value_unit == QLatin1String("peg") ? tr("peg units")
                         : map.value_unit == QLatin1String("coin0") && !map.composition.isEmpty()
                             ? map.composition.first().symbol
                             : map.value_unit;
    depth_->setText(tr("Coins in the pool: %1 %2 · balanced share %3 · imbalance %4 points")
                        .arg(format_compact(map.total_value), unit,
                             map.balanced_share_pct ? format_percent(*map.balanced_share_pct / 100.0) : dash(),
                             map.imbalance_pct ? QString::number(*map.imbalance_pct, 'f', 2) : dash()));
    QStringList notes;
    const bool assumed = std::any_of(map.composition.cbegin(), map.composition.cend(), [](const CurveCoin& c) {
        return c.valuation == QLatin1String("assumed_peg");
    });
    if (assumed)
        notes << tr("Shares assume every coin holds its peg.");
    if (map.slippage.fee_dynamic)
        notes << tr("The fee is dynamic.");
    map_note_->setText(notes.join(QLatin1Char(' ')));
}

void DefiPoolsTab::hover_chart(double x_fraction) {
    if (is_curve())
        curve_chart_->hover_at(QPointF(curve_chart_->width() * x_fraction, curve_chart_->height() - 80.0));
    else
        chart_->hover_at(QPointF(chart_->width() * x_fraction, chart_->height() / 2.0));
}

void DefiPoolsTab::clear_quote() {
    service_->cancel(DefiService::Slot::Quote);
    quote_result_->clear();
    quote_stamp_->clear();
}

void DefiPoolsTab::request_quote(const QString& amount) {
    amount_->setText(amount);
    clear_quote();
    const Pool* pool = selected_pool();
    if (!pool || quote_in_->currentIndex() < 0 || quote_out_->currentIndex() < 0)
        return;
    const auto coin = [pool](const QComboBox* combo) {
        const int i = combo->currentData().toInt();
        const int n = static_cast<int>(pool->tokens.size());
        return i < n ? pool->tokens.value(i) : pool->underlying.value(i - n);
    };
    const Token token = coin(quote_in_);
    const Token wanted = coin(quote_out_);
    if (token.address == wanted.address) {
        quote_result_->setText(tr("Choose two different coins."));
        return;
    }
    if (!token.decimals) {
        quote_result_->setText(tr("The decimals of %1 are unknown, so an amount cannot be converted.")
                                   .arg(token.symbol));
        return;
    }
    QString raw;
    if (!amount_to_raw(amount, *token.decimals, &raw)) {
        quote_result_->setText(tr("Enter a positive number with at most %1 decimal places (no separators).")
                                   .arg(*token.decimals));
        return;
    }
    quote_result_->setText(tr("Asking for a quote…"));
    const bool curve = is_curve();
    service_->fetch_quote(
        context_.chain, pool->id, token.address, wanted.address, raw,
        [this, curve](const DefiReply<QuoteResult>& r) {
            if (!r.ok) {
                quote_result_->setText(defi_error_text(r.error));
                return;
            }
            quote_stamp_->setText(defi_stamp_text(r.envelope));
            if (r.data.quotes.isEmpty()) {
                quote_result_->setText(tr("The server returned no quote."));
                return;
            }
            const Quote& q = r.data.quotes.first();
            if (!q.error.isEmpty()) {
                quote_result_->setText(tr("No quote: %1").arg(q.error));
                return;
            }
            const Token& in = r.data.token_in;
            const Token& out = r.data.token_out;
            const auto exact = [](const Amount& a, const Token& t) {
                return t.decimals && !a.raw.isEmpty() ? raw_to_amount(a.raw, *t.decimals) : dash();
            };
            const QString impact = q.price_impact_pct ? format_percent(*q.price_impact_pct / 100.0) : dash();
            // Uniswap takes its fee from the coin paid in, Curve from the coin paid out.
            const Token& fee_token = curve ? out : in;
            quote_result_->setText(
                tr("Expected out: %1 %2\nFee: %3 %4\nPrice impact: %5\nExecution price: %6 %2 per %7")
                    .arg(exact(q.amount_out, out), out.symbol, exact(q.fee, fee_token), fee_token.symbol, impact,
                         format_price(q.execution_price), in.symbol));
        });
}

} // namespace fincept::screens
