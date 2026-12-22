// src/screens/defi/DefiLendingTab.cpp
#include "screens/defi/DefiLendingTab.h"

#include "screens/defi/DefiBorrowersPage.h"
#include "screens/defi/DefiHistoryPanel.h"

#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QVBoxLayout>

namespace fincept::screens {

using namespace fincept::services::defi;

DefiLendingTab::DefiLendingTab(const DefiContext& context, QWidget* parent) : QWidget(parent), context_(context) {
    service_ = new DefiService(context_.config, this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    pages_ = new QTabWidget(this);
    pages_->setDocumentMode(true);
    pages_->addTab(build_page(Reserves, tr("One row per asset. Click one for its rate history."),
                              {tr("Asset"), tr("Flags"), tr("Supplied"), tr("Supplied $"), tr("Borrowed"), tr("Borrowed $"),
                               tr("Utilisation"), tr("Supply APY"), tr("Borrow APY"), tr("Max LTV"),
                               tr("Liq. threshold")}),
                   tr("Aave v3 reserves"));
    pages_->addTab(build_page(Markets, tr("Isolated markets, largest supply first. Click one for its rate history."),
                              {tr("Loan"), tr("Collateral"), tr("Warnings"), tr("LLTV"), tr("Supply $"),
                               tr("Borrow $"), tr("Available $"), tr("Utilisation"), tr("Supply APY"),
                               tr("Borrow APY")}),
                   tr("Morpho markets"));
    pages_->addTab(build_page(Vaults, tr("Vaults, largest first."),
                              {tr("Vault"), tr("Asset"), tr("Warnings"), tr("Total assets $"), tr("APY"),
                               tr("Net APY"), tr("Fee"), tr("Version")}),
                   tr("Morpho vaults"));
    borrowers_ = new DefiBorrowersPage(context_, this);
    pages_->addTab(borrowers_, tr("Borrowers"));
    connect(borrowers_, &DefiBorrowersPage::markets_wanted, this, [this]() {
        if (!views_[Markets].requested)
            load(Markets, false);
        else
            borrowers_->set_markets(markets_);
    });
    layout->addWidget(pages_);
    connect(pages_, &QTabWidget::currentChanged, this, [this]() {
        if (isVisible())
            activate();
    });
    reset(context_.chain);
}

QWidget* DefiLendingTab::build_page(Page page, const QString& note, const QStringList& headers) {
    View& view = views_[page];
    auto* widget = new QWidget(this);
    auto* v = new QVBoxLayout(widget);
    v->setContentsMargins(0, 8, 0, 0);
    auto* bar = new QHBoxLayout;
    view.stamp = defi_label({}, "defiStamp", widget);
    view.count = defi_label({}, "defiStamp", widget);
    view.more = new QPushButton(tr("LOAD MORE"), widget);
    view.more->hide();
    auto* refresh = new QPushButton(tr("REFRESH"), widget);
    connect(view.more, &QPushButton::clicked, this, [this, page]() { load(page, true); });
    connect(refresh, &QPushButton::clicked, this, [this, page]() { load(page, false); });
    bar->addWidget(defi_label(note, "defiStamp", widget));
    bar->addStretch();
    bar->addWidget(view.count);
    bar->addSpacing(10);
    bar->addWidget(view.stamp);
    bar->addWidget(view.more);
    bar->addWidget(refresh);
    v->addLayout(bar);
    view.table = defi_table(headers);
    if (page != Reserves) {
        // Long warnings must not push the figures off screen; the tooltip has them all.
        view.table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Interactive);
        view.table->setColumnWidth(2, 240);
    }
    view.pane = new DefiStatePane(view.table, context_, widget);
    if (page == Vaults) {
        v->addWidget(view.pane, 1);
        return widget;
    }
    auto* splitter = new QSplitter(Qt::Vertical, widget);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(view.pane);
    view.rates = new QWidget;
    view.rates->setObjectName(QStringLiteral("defiPanel"));
    auto* rates = new QVBoxLayout(view.rates);
    rates->setContentsMargins(0, 4, 0, 0);
    auto* head = new QHBoxLayout;
    view.rates_title = defi_label({}, "defiSection", view.rates);
    auto* close = new QPushButton(tr("CLOSE"), view.rates);
    head->addWidget(view.rates_title);
    head->addStretch();
    head->addWidget(close);
    rates->addLayout(head);
    view.history = new DefiHistoryPanel(context_, DefiHistoryPanel::Rates, view.rates);
    rates->addWidget(view.history, 1);
    splitter->addWidget(view.rates);
    splitter->setSizes({320, 360});
    view.rates->hide();
    v->addWidget(splitter, 1);
    connect(close, &QPushButton::clicked, this, [this, page]() {
        views_[page].rates->hide();
        views_[page].history->set_subject(context_.chain, QString());
        const QSignalBlocker block(views_[page].table);
        views_[page].table->clearSelection();
    });
    connect(view.table, &QTableWidget::itemSelectionChanged, this, [this, page]() {
        const auto selected = views_[page].table->selectionModel()->selectedRows();
        if (!selected.isEmpty())
            show_rates(page, views_[page].table->item(selected.first().row(), 0)->data(Qt::UserRole).toString());
    });
    return widget;
}

void DefiLendingTab::reset(int chain) {
    context_.chain = chain;
    for (const auto slot : {DefiService::Slot::Reserves, DefiService::Slot::Markets, DefiService::Slot::Vaults})
        service_->cancel(slot);
    borrowers_->reset(chain);
    reserves_.clear();
    markets_.clear();
    vaults_.clear();
    for (View& view : views_) {
        view.requested = false;
        view.stamp->clear();
        view.count->clear();
        view.more->hide();
        {
            const QSignalBlocker block(view.table);
            view.table->setRowCount(0);
        }
        if (view.rates) {
            view.rates->hide();
            view.history->set_subject(chain, QString());
        }
        view.pane->show_empty(tr("Not loaded"), tr("Press REFRESH to read this list."));
    }
}

void DefiLendingTab::show_rates(Page page, const QString& id) {
    View& view = views_[page];
    if (!view.history || id.isEmpty())
        return;
    QString name;
    if (page == Reserves) {
        for (const AaveReserve& r : std::as_const(reserves_)) {
            if (r.asset == id)
                name = defi_asset_name(reserves_, r.symbol, r.asset);
        }
    } else {
        for (const MorphoMarket& m : std::as_const(markets_)) {
            if (m.id == id)
                name = m.loan_symbol + QStringLiteral(" / ") +
                       (m.collateral_symbol.isEmpty() ? tr("none (idle)") : m.collateral_symbol);
        }
    }
    view.rates_title->setText(tr("%1 · SUPPLY AND BORROW APY").arg(name));
    view.rates->show();
    view.history->set_subject(context_.chain,
                              (page == Reserves ? QStringLiteral("lending/aave-v3/reserves/")
                                                : QStringLiteral("lending/morpho/markets/")) +
                                  id);
}

void DefiLendingTab::set_protocols(const QStringList& protocols) {
    pages_->setTabVisible(Reserves, defi_offers(protocols, "aave-v3"));
    pages_->setTabVisible(Markets, defi_offers(protocols, "morpho"));
    pages_->setTabVisible(Vaults, defi_offers(protocols, "morpho"));
    borrowers_->set_protocols(protocols);
}

void DefiLendingTab::activate() {
    const Page page = static_cast<Page>(pages_->currentIndex());
    if (pages_->currentIndex() >= PageCount) {
        // Borrowers asks only when told to: it can start a long job. Its market names are a list read.
        if (borrowers_->wants_markets() && !views_[Markets].requested)
            load(Markets, false);
        return;
    }
    if (!views_[page].requested)
        load(page, false);
}

void DefiLendingTab::show_page(Page page) {
    pages_->setCurrentIndex(page);
    if (page == PageCount)
        return;
    activate();
}

void DefiLendingTab::load(Page page, bool append) {
    View& view = views_[page];
    view.requested = true;
    view.more->setEnabled(false);
    if (append) {
        view.stamp->setText(tr("Loading…"));
    } else {
        view.stamp->clear();
        view.count->clear();
        view.more->hide();
        view.pane->show_loading(tr("Reading the list…"));
    }

    switch (page) {
        case Reserves:
            service_->fetch_reserves(context_.chain, [this](const DefiReply<QVector<AaveReserve>>& r) {
                if (!r.ok) {
                    failed(Reserves, r.error, false);
                    return;
                }
                reserves_ = r.data;
                views_[Reserves].stamp->setText(defi_stamp_text(r.envelope));
                render(Reserves);
                set_counts(Reserves, static_cast<int>(reserves_.size()));
            });
            break;
        case Markets: {
            const int offset = append ? static_cast<int>(markets_.size()) : 0;
            service_->fetch_markets(context_.chain, offset, [this, append](const DefiReply<MorphoMarketPage>& r) {
                if (!r.ok) {
                    failed(Markets, r.error, append);
                    return;
                }
                if (!append)
                    markets_.clear();
                markets_ += r.data.markets;
                borrowers_->set_markets(markets_);
                views_[Markets].stamp->setText(defi_stamp_text(r.envelope));
                render(Markets);
                set_counts(Markets, r.data.markets.isEmpty() ? static_cast<int>(markets_.size()) : r.data.total);
            });
            break;
        }
        case Vaults: {
            const int offset = append ? static_cast<int>(vaults_.size()) : 0;
            service_->fetch_vaults(context_.chain, offset, [this, append](const DefiReply<MorphoVaultPage>& r) {
                if (!r.ok) {
                    failed(Vaults, r.error, append);
                    return;
                }
                if (!append)
                    vaults_.clear();
                vaults_ += r.data.vaults;
                views_[Vaults].stamp->setText(defi_stamp_text(r.envelope));
                render(Vaults);
                set_counts(Vaults, r.data.vaults.isEmpty() ? static_cast<int>(vaults_.size()) : r.data.total);
            });
            break;
        }
        case PageCount:
            break;
    }
}

void DefiLendingTab::failed(Page page, const DefiError& error, bool append) {
    View& view = views_[page];
    if (append) {
        // The rows already shown stay; the next page can be asked for again.
        view.stamp->setText(defi_error_text(error));
        view.more->setEnabled(true);
        return;
    }
    view.pane->show_error(error, [this, page]() { load(page, false); });
}

void DefiLendingTab::set_counts(Page page, int total) {
    View& view = views_[page];
    const int shown = view.table->rowCount();
    view.count->setText(shown < total ? tr("%1 of %2").arg(shown).arg(total) : tr("%1 rows").arg(shown));
    view.more->setVisible(shown < total);
    view.more->setEnabled(true);
}

void DefiLendingTab::render(Page page) {
    View& view = views_[page];
    QTableWidget* t = view.table;
    // Filling is not choosing: a row's history is asked for only on the user's click.
    const QSignalBlocker block(t);
    const auto number = [t](int row, int column, const QString& text, const OptNum& value) {
        t->setItem(row, column, defi_number_item(text, value));
    };
    const auto usd = [&number](int row, int column, const Amount& a) { number(row, column, format_usd(a.usd), a.usd); };
    const auto pct = [&number](int row, int column, const OptNum& v) { number(row, column, format_percent(v), v); };
    const auto bps = [](const OptNum& v) { return v ? OptNum(*v / 10000.0) : std::nullopt; };

    if (page == Reserves) {
        const QHash<QString, QString> flag_names = {
            {QStringLiteral("inactive"), tr("inactive")},
            {QStringLiteral("frozen"), tr("frozen")},
            {QStringLiteral("paused"), tr("paused")},
            {QStringLiteral("no_borrowing"), tr("no borrowing")},
            {QStringLiteral("no_collateral"), tr("not collateral")},
            {QStringLiteral("siloed"), tr("siloed")},
            {QStringLiteral("isolated"), tr("isolated")},
        };
        defi_begin_fill(t, static_cast<int>(reserves_.size()));
        int row = 0;
        for (const AaveReserve& r : std::as_const(reserves_)) {
            auto* asset = defi_text_item(defi_asset_name(reserves_, r.symbol, r.asset));
            asset->setToolTip(r.name + QLatin1Char('\n') + r.asset);
            asset->setData(Qt::UserRole, r.asset);
            t->setItem(row, 0, asset);
            QStringList flags;
            for (const QString& flag : r.flags)
                flags << flag_names.value(flag, flag);
            t->setItem(row, 1,
                       r.errors.isEmpty() ? new QTableWidgetItem(flags.join(QStringLiteral(", ")))
                                          : defi_warning_item(flags, r.errors));
            number(row, 2, format_compact(r.supplied.amount), r.supplied.amount);
            usd(row, 3, r.supplied);
            number(row, 4, format_compact(r.borrowed.amount), r.borrowed.amount);
            usd(row, 5, r.borrowed);
            pct(row, 6, r.utilisation);
            pct(row, 7, r.supply_apy);
            pct(row, 8, r.borrow_apy);
            pct(row, 9, bps(r.ltv_bps));
            pct(row, 10, bps(r.liquidation_threshold_bps));
            ++row;
        }
    } else if (page == Markets) {
        defi_begin_fill(t, static_cast<int>(markets_.size()));
        int row = 0;
        for (const MorphoMarket& m : std::as_const(markets_)) {
            auto* loan = defi_text_item(m.loan_symbol);
            loan->setToolTip(m.id);
            loan->setData(Qt::UserRole, m.id);
            t->setItem(row, 0, loan);
            t->setItem(row, 1, defi_text_item(m.collateral_symbol.isEmpty() ? tr("none (idle)") : m.collateral_symbol));
            QStringList warnings = m.warnings;
            if (m.abandoned)
                warnings.prepend(tr("abandoned"));
            auto* caution = defi_warning_item(warnings, m.errors);
            if (m.abandoned)
                caution->setToolTip(tr("Abandoned: the market is fully lent out and unused, so its debt grows only on "
                                       "paper.") +
                                    QLatin1Char('\n') + caution->toolTip());
            t->setItem(row, 2, caution);
            pct(row, 3, m.lltv);
            usd(row, 4, m.supplied);
            usd(row, 5, m.borrowed);
            usd(row, 6, m.liquidity);
            pct(row, 7, m.utilisation);
            pct(row, 8, m.supply_apy);
            pct(row, 9, m.borrow_apy);
            ++row;
        }
    } else {
        defi_begin_fill(t, static_cast<int>(vaults_.size()));
        int row = 0;
        for (const MorphoVault& v : std::as_const(vaults_)) {
            auto* name = defi_text_item(v.name);
            name->setToolTip(v.name + QLatin1Char('\n') + v.address);
            t->setItem(row, 0, name);
            t->setItem(row, 1, defi_text_item(v.asset_symbol));
            t->setItem(row, 2, defi_warning_item(v.warnings, v.errors));
            usd(row, 3, v.total_assets);
            pct(row, 4, v.apy);
            pct(row, 5, v.net_apy);
            pct(row, 6, v.fee);
            t->setItem(row, 7, defi_text_item(v.version));
            ++row;
        }
    }
    defi_end_fill(t);
    view.pane->show_content();
}

} // namespace fincept::screens
