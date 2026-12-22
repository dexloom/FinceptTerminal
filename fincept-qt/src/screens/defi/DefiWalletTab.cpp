// src/screens/defi/DefiWalletTab.cpp
#include "screens/defi/DefiWalletTab.h"

#include "ui/theme/Theme.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QScrollArea>

namespace fincept::screens {

using namespace fincept::services::defi;

namespace {

/// Label over figure, the account summary's unit.
QWidget* defi_tile(const QString& caption, const QString& value, const char* value_name = "defiTileValue") {
    auto* tile = new QWidget;
    tile->setObjectName(QStringLiteral("defiTile"));
    tile->setAttribute(Qt::WA_StyledBackground);
    auto* v = new QVBoxLayout(tile);
    v->setContentsMargins(10, 6, 10, 6);
    v->setSpacing(2);
    v->addWidget(defi_label(caption, "defiStamp", tile));
    v->addWidget(defi_label(value, value_name, tile));
    return tile;
}

QString defi_amount_text(const Amount& a, const QString& symbol) {
    if (!a.raw.isEmpty() && is_zero_raw(a.raw))
        return QStringLiteral("0");
    return a.amount ? format_compact(a.amount) + QLatin1Char(' ') + symbol : dash();
}

/// Health below 1 can be liquidated; near 1 is a warning.
const char* defi_health_style(const OptNum& hf) {
    if (!hf)
        return "defiTileValue";
    return *hf < 1.0 ? "defiTileDanger" : *hf < 1.2 ? "defiTileWarn" : "defiTileValue";
}

} // namespace

DefiWalletTab::DefiWalletTab(const DefiContext& context, QWidget* parent) : QWidget(parent), context_(context) {
    service_ = new DefiService(context_.config, this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);

    auto* row = new QHBoxLayout;
    address_ = new QLineEdit(this);
    address_->setPlaceholderText(tr("Paste any wallet address (0x…) — read-only, nothing is connected"));
    address_->setAccessibleName(tr("Wallet address"));
    auto* show = new QPushButton(tr("SHOW POSITIONS"), this);
    show->setObjectName(QStringLiteral("defiPrimary"));
    connect(show, &QPushButton::clicked, this, [this]() { show_wallet(address_->text()); });
    connect(address_, &QLineEdit::returnPressed, this, [this]() { show_wallet(address_->text()); });
    row->addWidget(address_, 1);
    row->addWidget(show);
    layout->addLayout(row);

    input_error_ = defi_label({}, "defiError", this);
    input_error_->hide();
    layout->addWidget(input_error_);
    stamp_ = defi_label({}, "defiStamp", this);
    stamp_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(stamp_);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    page->setObjectName(QStringLiteral("defiPanel"));
    results_ = new QVBoxLayout(page);
    results_->setContentsMargins(8, 8, 8, 8);
    scroll->setWidget(page);
    pane_ = new DefiStatePane(scroll, context_, this);
    layout->addWidget(pane_, 1);
    reset(context_.chain);
}

void DefiWalletTab::reset(int chain) {
    context_.chain = chain;
    service_->cancel(DefiService::Slot::Wallet);
    stamp_->clear();
    input_error_->hide();
    pane_->show_empty(tr("No address shown"), tr("Paste an address to see its Aave and Morpho positions."));
}

void DefiWalletTab::show_wallet(const QString& text) {
    const QString address = text.trimmed();
    address_->setText(address);
    if (!is_address(address)) {
        service_->cancel(DefiService::Slot::Wallet);
        input_error_->setText(tr("An address has 40 hex digits after 0x."));
        input_error_->show();
        stamp_->clear();
        pane_->show_empty(tr("No address shown"), tr("Paste an address to see its Aave and Morpho positions."));
        return;
    }
    load(address);
}

void DefiWalletTab::load(const QString& address) {
    input_error_->hide();
    stamp_->clear();
    pane_->show_loading(tr("Reading positions…"));
    service_->fetch_wallet(context_.chain, address, [this, address](const DefiReply<Wallet>& r) {
        if (!r.ok) {
            pane_->show_error(r.error, [this, address]() { load(address); });
            return;
        }
        stamp_->setText(tr("%1 · %2").arg(r.data.address, defi_stamp_text(r.envelope)));
        render(r.data);
        pane_->show_content();
    });
}

void DefiWalletTab::render(const Wallet& wallet) {
    while (QLayoutItem* item = results_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    QWidget* page = results_->parentWidget();
    for (const WalletSection& section : wallet.sections) {
        const bool aave = section.protocol == QLatin1String("aave-v3");
        const bool morpho = section.protocol == QLatin1String("morpho");
        results_->addWidget(defi_label(aave     ? tr("AAVE V3")
                                       : morpho ? tr("MORPHO")
                                                : section.protocol.toUpper(),
                                       "defiSection", page));
        // One protocol's failure never hides the other's positions.
        QString problem;
        if (!section.error.isEmpty())
            problem = tr("Could not read this protocol: %1").arg(defi_plain_reason(section.error));
        else if (!aave && !morpho)
            problem = tr("Not supported by this version.");
        else if (!section.aave && !section.morpho)
            problem = tr("The server sent no data for this protocol.");
        if (!problem.isEmpty()) {
            auto* label = defi_label(problem, "defiError", page);
            label->setWordWrap(true);
            results_->addWidget(label);
        }
        if (section.aave)
            add_aave(results_, *section.aave);
        if (section.morpho)
            add_morpho(results_, *section.morpho);
        results_->addSpacing(14);
    }
    if (wallet.sections.isEmpty())
        results_->addWidget(defi_label(tr("The server reported no protocols."), "defiText", page));
    results_->addStretch();
}

void DefiWalletTab::add_aave(QVBoxLayout* layout, const AaveAccount& a) {
    QWidget* page = layout->parentWidget();
    auto* tiles = new QWidget(page);
    auto* h = new QHBoxLayout(tiles);
    h->setContentsMargins(0, 0, 0, 0);
    const QString health = a.health_factor ? QString::number(*a.health_factor, 'f', 2)
                           : a.has_debt    ? dash()
                                           : tr("no debt");
    h->addWidget(defi_tile(tr("Health factor"), health, defi_health_style(a.health_factor)));
    h->addWidget(defi_tile(tr("Collateral"), format_usd(a.collateral_usd)));
    h->addWidget(defi_tile(tr("Debt"), format_usd(a.debt_usd)));
    h->addWidget(defi_tile(tr("Can still borrow"), format_usd(a.available_borrows_usd)));
    h->addWidget(defi_tile(tr("Liquidation threshold"),
                           a.liquidation_threshold_bps && *a.liquidation_threshold_bps > 0
                               ? format_percent(*a.liquidation_threshold_bps / 10000.0)
                               : dash()));
    h->addStretch();
    layout->addWidget(tiles);

    if (a.reserves.isEmpty()) {
        layout->addWidget(defi_label(tr("No supplies or borrows on Aave."), "defiText", page));
        return;
    }
    QTableWidget* t = defi_table({tr("Asset"), tr("Supplied"), tr("Supplied $"), tr("As collateral"),
                                  tr("Supply APY"), tr("Borrowed"), tr("Borrowed $"), tr("Borrow APY"), tr("Notes")},
                                 page);
    defi_begin_fill(t, static_cast<int>(a.reserves.size()));
    int row = 0;
    for (const AaveUserReserve& r : a.reserves) {
        auto* asset = defi_text_item(defi_asset_name(a.reserves, r.symbol, r.asset));
        asset->setToolTip(r.asset);
        t->setItem(row, 0, asset);
        t->setItem(row, 1, defi_number_item(defi_amount_text(r.supplied, r.symbol), r.supplied.amount));
        t->setItem(row, 2, defi_number_item(format_usd(r.supplied.usd), r.supplied.usd));
        t->setItem(row, 3, defi_text_item(r.collateral ? tr("yes") : tr("no")));
        t->setItem(row, 4, defi_number_item(format_percent(r.supply_apy), r.supply_apy));
        t->setItem(row, 5, defi_number_item(defi_amount_text(r.borrowed, r.symbol), r.borrowed.amount));
        t->setItem(row, 6, defi_number_item(format_usd(r.borrowed.usd), r.borrowed.usd));
        t->setItem(row, 7, defi_number_item(format_percent(r.borrow_apy), r.borrow_apy));
        t->setItem(row, 8, defi_warning_item({}, r.errors));
        ++row;
    }
    defi_end_fill(t);
    defi_fit_height(t);
    layout->addWidget(t);
}

void DefiWalletTab::add_morpho(QVBoxLayout* layout, const MorphoAccount& a) {
    QWidget* page = layout->parentWidget();
    if (a.searched_markets && a.searched_vaults) {
        QString text = tr("Searched %1 markets and %2 vaults.").arg(*a.searched_markets).arg(*a.searched_vaults);
        if (!a.notes.isEmpty())
            text += QStringLiteral(" ⚠ ") + a.notes.join(QStringLiteral("; "));
        auto* searched = defi_label(text, a.notes.isEmpty() ? "defiStamp" : "defiWarn", page);
        searched->setWordWrap(true);
        layout->addWidget(searched);
    }

    layout->addWidget(defi_label(tr("Markets"), "defiHeading", page));
    if (a.markets.isEmpty()) {
        layout->addWidget(defi_label(tr("No market positions."), "defiText", page));
    } else {
        QTableWidget* t = defi_table({tr("Loan / collateral"), tr("Health factor"), tr("Supplied"), tr("Borrowed"),
                                      tr("Collateral"), tr("Collateral $"), tr("Liquidation price"),
                                      tr("Oracle price"), tr("LTV / LLTV"), tr("Warnings")},
                                     page);
        defi_begin_fill(t, static_cast<int>(a.markets.size()));
        int row = 0;
        for (const MorphoPosition& p : a.markets) {
            auto* pair = defi_text_item(p.loan_symbol + QStringLiteral(" / ") +
                                        (p.collateral_symbol.isEmpty() ? dash() : p.collateral_symbol));
            pair->setToolTip(p.market_id);
            t->setItem(row, 0, pair);
            const bool borrowed = !p.borrowed.raw.isEmpty() && !is_zero_raw(p.borrowed.raw);
            auto* health = defi_number_item(p.health_factor ? QString::number(*p.health_factor, 'f', 2)
                                            : borrowed     ? dash()
                                                           : tr("no debt"),
                                            p.health_factor);
            if (!p.healthy || (p.health_factor && *p.health_factor < 1.2))
                health->setForeground(QColor(!p.healthy ? ui::colors::DANGER() : ui::colors::WARNING()));
            t->setItem(row, 1, health);
            t->setItem(row, 2, defi_number_item(defi_amount_text(p.supplied, p.loan_symbol), p.supplied.amount));
            t->setItem(row, 3, defi_number_item(defi_amount_text(p.borrowed, p.loan_symbol), p.borrowed.amount));
            t->setItem(row, 4,
                       defi_number_item(defi_amount_text(p.collateral, p.collateral_symbol), p.collateral.amount));
            t->setItem(row, 5, defi_number_item(format_usd(p.collateral_usd), p.collateral_usd));
            auto* liquidation = defi_number_item(format_price(p.liquidation_price), p.liquidation_price);
            liquidation->setToolTip(tr("%1 per %2").arg(p.loan_symbol, p.collateral_symbol));
            t->setItem(row, 6, liquidation);
            t->setItem(row, 7, defi_number_item(format_price(p.oracle_price), p.oracle_price));
            t->setItem(row, 8, defi_number_item(format_percent(p.ltv) + QStringLiteral(" / ") + format_percent(p.lltv),
                                                p.ltv));
            t->setItem(row, 9, defi_warning_item(p.warnings, p.errors));
            ++row;
        }
        defi_end_fill(t);
        defi_fit_height(t);
        layout->addWidget(t);
    }

    layout->addWidget(defi_label(tr("Vaults"), "defiHeading", page));
    if (a.vaults.isEmpty()) {
        layout->addWidget(defi_label(tr("No vault positions."), "defiText", page));
        return;
    }
    QTableWidget* t = defi_table({tr("Vault"), tr("Version"), tr("Assets"), tr("Value $"), tr("Notes")}, page);
    defi_begin_fill(t, static_cast<int>(a.vaults.size()));
    int row = 0;
    for (const MorphoVaultPosition& v : a.vaults) {
        t->setItem(row, 0, defi_text_item(v.vault));
        t->setItem(row, 1, defi_text_item(v.version));
        t->setItem(row, 2, defi_number_item(defi_amount_text(v.assets, v.asset_symbol), v.assets.amount));
        t->setItem(row, 3, defi_number_item(format_usd(v.assets.usd), v.assets.usd));
        t->setItem(row, 4, defi_warning_item({}, v.errors));
        ++row;
    }
    defi_end_fill(t);
    defi_fit_height(t);
    layout->addWidget(t);
}

} // namespace fincept::screens
