// src/screens/defi/DefiBorrowersPage.cpp
#include "screens/defi/DefiBorrowersPage.h"

#include "screens/defi/DefiJobBox.h"
#include "ui/theme/Theme.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

using namespace fincept::services::defi;

namespace {
constexpr const char* kBorrowersMaxHf = "1.1"; ///< "close to liquidation"
constexpr int kBorrowersLimit = 100;

/// Health factor or amount with two decimals; something tiny is not shown as zero.
QString format_two(const OptNum& v) {
    if (!v)
        return dash();
    if (*v > 0 && *v < 0.01)
        return QStringLiteral("<0.01");
    return *v < 1000 ? QLocale(QLocale::English).toString(*v, 'f', 2) : format_compact(v);
}

/// A count of accounts, grouped; a dash when the server does not say.
QString format_count(const OptNum& v) {
    return v ? QLocale(QLocale::English).toString(*v, 'f', 0) : dash();
}

QString protocol_name(const QString& protocol) {
    if (protocol == QLatin1String("morpho"))
        return DefiBorrowersPage::tr("Morpho");
    return protocol == QLatin1String("aave-v4") ? DefiBorrowersPage::tr("Aave v4") : DefiBorrowersPage::tr("Aave v3");
}
} // namespace

DefiBorrowersPage::DefiBorrowersPage(const DefiContext& context, QWidget* parent)
    : QWidget(parent), context_(context) {
    service_ = new DefiService(context_.config, this);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 8, 0, 0);
    auto* bar = new QHBoxLayout;
    protocol_ = new QComboBox(this);
    // Aave v4 is offered only on a chain that lists it (set_protocols).
    for (const char* protocol : {"aave-v3", "morpho"})
        protocol_->addItem(protocol_name(QLatin1String(protocol)), QLatin1String(protocol));
    protocol_->setAccessibleName(tr("Protocol"));
    market_ = new QComboBox(this);
    market_->setEditable(true);
    market_->setInsertPolicy(QComboBox::NoInsert);
    market_->addItem(tr("All markets"), QString());
    market_->setMinimumWidth(280);
    market_->setAccessibleName(tr("Morpho market, or its id"));
    market_->setToolTip(tr("Pick a market or paste its id"));
    spoke_ = new QComboBox(this);
    spoke_->addItem(tr("All spokes"), QString());
    spoke_->setMinimumWidth(220);
    spoke_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    spoke_->setAccessibleName(tr("Aave v4 spoke"));
    spoke_->setToolTip(tr("A spoke is a market of its own: a wallet has one health factor in each"));
    max_hf_ = new QLineEdit(QLatin1String(kBorrowersMaxHf), this);
    max_hf_->setFixedWidth(90);
    max_hf_->setPlaceholderText(tr("any"));
    max_hf_->setAccessibleName(tr("Highest health factor"));
    sort_ = new QComboBox(this);
    sort_->addItem(tr("Lowest health factor"), QStringLiteral("hf"));
    sort_->addItem(tr("Largest debt"), QStringLiteral("debt"));
    sort_->setAccessibleName(tr("Order"));
    sort_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    min_debt_ = new QLineEdit(this);
    min_debt_->setFixedWidth(120);
    min_debt_->setPlaceholderText(tr("default"));
    min_debt_->setAccessibleName(tr("Debt at least"));
    hide_bad_ = new QCheckBox(tr("Hide bad debt"), this);
    hide_bad_->setToolTip(tr("Debts no liquidation can repay in full: the collateral is worth less than the debt"));
    show_abandoned_ = new QCheckBox(tr("Show abandoned markets"), this);
    show_abandoned_->setToolTip(tr("Abandoned: the market is fully lent out and unused, so its debt grows only on paper."));
    auto* load_button = new QPushButton(tr("LOAD"), this);
    load_button->setObjectName(QStringLiteral("defiPrimary"));
    live_ = new QCheckBox(tr("Live"), this);
    live_->setToolTip(tr("Positions at the latest block, asked for again every few seconds while this page is shown. "
                         "Changed filters apply with LOAD."));
    // Two rows: in one they would force the whole screen wider than a laptop window.
    bar->addWidget(protocol_);
    bar->addWidget(market_);
    bar->addWidget(spoke_);
    bar->addWidget(sort_);
    bar->addWidget(load_button);
    bar->addWidget(live_);
    bar->addStretch();
    stamp_ = defi_label({}, "defiStamp", this);
    bar->addWidget(stamp_);
    layout->addLayout(bar);
    auto* filters = new QHBoxLayout;
    filters->addWidget(defi_label(tr("Health factor up to"), "defiStamp", this));
    filters->addWidget(max_hf_);
    filters->addSpacing(10);
    min_debt_label_ = defi_label(tr("Debt at least"), "defiStamp", this);
    filters->addWidget(min_debt_label_);
    filters->addWidget(min_debt_);
    filters->addSpacing(10);
    filters->addWidget(hide_bad_);
    filters->addWidget(show_abandoned_);
    filters->addStretch();
    layout->addLayout(filters);
    input_error_ = defi_label({}, "defiError", this);
    layout->addWidget(input_error_);
    summary_ = defi_label({}, "defiStamp", this);
    summary_->setWordWrap(true);
    layout->addWidget(summary_);
    live_note_ = defi_label({}, "defiStamp", this);
    live_warning_ = defi_label({}, "defiWarn", this);
    for (QLabel* label : {live_note_, live_warning_}) {
        label->setWordWrap(true);
        label->hide();
        layout->addWidget(label);
    }

    table_ = defi_table({tr("Address"), tr("Health factor"), tr("Debt"), tr("Debt $"), tr("Collateral"), tr("Market"),
                         tr("LLTV")});
    table_->setAccessibleName(tr("Borrowers; activate a row to open the wallet"));
    stack_ = new QStackedWidget(this);
    pane_ = new DefiStatePane(table_, context_, stack_);
    job_ = new DefiJobBox(context_, stack_);
    connect(job_, &DefiJobBox::finished, this, [this]() { load(true); }); // the ranking is ready now
    connect(job_, &DefiJobBox::cancelled, this, [this]() {
        end_live();
        stack_->setCurrentWidget(pane_);
        pane_->show_empty(tr("Cancelled"), tr("Press LOAD to start again."));
    });
    connect(job_, &DefiJobBox::failed, this, [this](const DefiError& error) {
        stack_->setCurrentWidget(pane_);
        if (live_->isChecked())
            live_failed(error);
        else
            pane_->show_error(error, [this]() { load(); });
    });
    stack_->addWidget(pane_);
    stack_->addWidget(job_);
    layout->addWidget(stack_, 1);

    connect(load_button, &QPushButton::clicked, this, [this]() { load(); });
    connect(max_hf_, &QLineEdit::returnPressed, this, [this]() { load(); });
    connect(min_debt_, &QLineEdit::returnPressed, this, [this]() { load(); });
    connect(protocol_, &QComboBox::currentIndexChanged, this, [this]() {
        reset(context_.chain);
        update_controls();
        if (protocol_->currentData().toString() == QLatin1String("morpho"))
            emit markets_wanted();
        fetch_spokes();
    });
    connect(live_, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) {
            live_unticked();
            return;
        }
        load();
        if (!input_error_->text().isEmpty())
            end_live(); // nothing was asked
    });
    refresh_timer_.setSingleShot(true);
    connect(&refresh_timer_, &QTimer::timeout, this, [this]() {
        if (on_screen())
            request();
    });
    connect(market_, &QComboBox::currentTextChanged, this, [this]() { update_controls(); });
    // The default limit belongs to the health-factor order. A ranking by debt is of everyone, not
    // silently of those near liquidation; what the user typed stays.
    connect(max_hf_, &QLineEdit::textEdited, this, [this]() { max_hf_typed_ = true; });
    connect(sort_, &QComboBox::currentIndexChanged, this, [this]() {
        if (!max_hf_typed_)
            max_hf_->setText(sort_->currentData().toString() == QLatin1String("hf") ? QLatin1String(kBorrowersMaxHf)
                                                                                  : QLatin1String());
    });
    connect(table_, &QTableWidget::cellClicked, this, [this](int row, int) {
        const QString user = table_->item(row, 0)->text();
        if (is_address(user) && context_.open_wallet)
            context_.open_wallet(user);
    });
    update_controls();
    reset(context_.chain);
}

QString DefiBorrowersPage::market_id() const {
    if (protocol_->currentData().toString() != QLatin1String("morpho"))
        return {};
    const int index = market_->findText(market_->currentText());
    return index >= 0 ? market_->itemData(index).toString() : market_->currentText().trimmed();
}

void DefiBorrowersPage::update_controls() {
    const bool morpho = protocol_->currentData().toString() == QLatin1String("morpho");
    const bool one_market = morpho && !market_id().isEmpty();
    market_->setVisible(morpho);
    spoke_->setVisible(protocol_->currentData().toString() == QLatin1String("aave-v4"));
    show_abandoned_->setVisible(morpho);
    // Morpho debts are in each market's own loan token: across markets they compare in USD only.
    const int by_usd = sort_->findData(QStringLiteral("debt_usd"));
    if (morpho && by_usd < 0)
        sort_->addItem(tr("Largest debt (USD)"), QStringLiteral("debt_usd"));
    else if (!morpho && by_usd >= 0)
        sort_->removeItem(by_usd);
    const bool by_debt = !morpho || one_market;
    sort_->setItemData(1, by_debt ? QVariant() : QVariant(0), Qt::UserRole - 1);
    if (morpho)
        sort_->setItemData(2, one_market ? QVariant(0) : QVariant(), Qt::UserRole - 1);
    sort_->setToolTip(!morpho ? QString()
                      : one_market ? tr("Within one market debts compare in its loan token.")
                                   : tr("Across markets debts compare in USD."));
    if (!by_debt && sort_->currentIndex() == 1)
        sort_->setCurrentIndex(2);
    else if (one_market && sort_->currentIndex() == 2)
        sort_->setCurrentIndex(1);
    min_debt_label_->setText(!morpho ? tr("Debt at least (USD)")
                             : one_market ? tr("Debt at least (tokens)")
                                          : tr("Debt at least (USD)"));
}

void DefiBorrowersPage::set_markets(const QVector<MorphoMarket>& markets) {
    const QString current = market_->currentText();
    const QSignalBlocker block(market_);
    market_->clear();
    market_->addItem(tr("All markets"), QString());
    market_names_.clear();
    loan_symbols_.clear();
    for (const MorphoMarket& m : markets) {
        if (m.collateral_symbol.isEmpty())
            continue; // an idle market has no borrowers
        const QString name = m.loan_symbol + QStringLiteral(" / ") + m.collateral_symbol;
        market_->addItem(QStringLiteral("%1 · %2…").arg(name, m.id.left(8)), m.id);
        market_names_.insert(m.id, name);
        loan_symbols_.insert(m.id, m.loan_symbol);
    }
    const int index = market_->findText(current);
    if (index >= 0)
        market_->setCurrentIndex(index);
    else
        market_->setEditText(current);
}

bool DefiBorrowersPage::wants_markets() const {
    return protocol_->currentData().toString() == QLatin1String("morpho") && market_->count() <= 1;
}

void DefiBorrowersPage::set_protocol(const QString& protocol) {
    protocol_->setCurrentIndex(std::max(0, protocol_->findData(protocol)));
}

void DefiBorrowersPage::set_protocols(const QStringList& protocols) {
    const QString current = protocol_->currentData().toString();
    QStringList offered;
    for (const char* protocol : {"aave-v3", "aave-v4", "morpho"}) {
        // v4 is newer than the screen's servers may be: not offered on a guess.
        const bool newer = QLatin1String(protocol) == QLatin1String("aave-v4");
        if (newer ? protocols.contains(QLatin1String(protocol)) : defi_offers(protocols, protocol))
            offered << QLatin1String(protocol);
    }
    QStringList listed;
    for (int i = 0; i < protocol_->count(); ++i)
        listed << protocol_->itemData(i).toString();
    if (offered == listed || offered.isEmpty())
        return;
    {
        const QSignalBlocker block(protocol_);
        protocol_->clear();
        for (const QString& protocol : std::as_const(offered))
            protocol_->addItem(protocol_name(protocol), protocol);
        protocol_->setCurrentIndex(std::max(0, protocol_->findData(current)));
    }
    reset(context_.chain);
    update_controls();
}

void DefiBorrowersPage::reset(int chain) {
    if (chain != context_.chain) {
        set_markets({}); // another network's markets
        market_->setEditText(tr("All markets"));
        service_->cancel(DefiService::Slot::Spokes);
        const QSignalBlocker block(spoke_);
        while (spoke_->count() > 1)
            spoke_->removeItem(1);
    }
    context_.chain = chain;
    end_live();
    in_flight_ = false;
    live_note_->hide();
    live_warning_->hide();
    job_->stop();
    service_->cancel(DefiService::Slot::Borrowers);
    job_->forget_refusal();
    input_error_->clear();
    summary_->clear();
    stamp_->clear();
    table_->setRowCount(0);
    stack_->setCurrentWidget(pane_);
    pane_->show_empty(tr("Who is closest to liquidation"),
                      tr("Press LOAD. The server may need a few minutes to read every account the first time."));
}

void DefiBorrowersPage::load(bool build_agreed) {
    const QString market = market_id();
    const QString max_hf = max_hf_->text().trimmed();
    bool number = false;
    const double hf = max_hf.toDouble(&number);
    input_error_->clear();
    if (!max_hf.isEmpty() && (!number || hf <= 0)) {
        input_error_->setText(tr("The health factor limit is a positive number, or empty for any."));
        return;
    }
    if (!market.isEmpty() && !is_pool_id(market)) {
        input_error_->setText(tr("A market id is 0x followed by 64 hex digits."));
        return;
    }
    const QString min_debt = min_debt_->text().trimmed();
    bool amount_ok = false;
    const double amount = min_debt.toDouble(&amount_ok);
    if (!min_debt.isEmpty() && (!amount_ok || amount < 0)) {
        input_error_->setText(tr("\"Debt at least\" is an amount, 0 to show all, or empty for the default."));
        return;
    }
    job_->stop();
    // Nothing of what was asked before is wanted, and nothing is refreshed until this is here.
    refresh_timer_.stop();
    following_ = false;
    in_flight_ = false;
    service_->cancel(DefiService::Slot::Borrowers);
    live_note_->hide();
    live_warning_->hide();
    fetch_spokes();
    summary_->clear();
    stamp_->clear();
    stack_->setCurrentWidget(pane_);
    const int chain = context_.chain;
    // What is asked for now, whatever the fields say by the time the answer is here.
    DefiService::BorrowerQuery query;
    query.protocol = protocol_->currentData().toString();
    query.market = query.protocol == QLatin1String("aave-v4") ? spoke_->currentData().toString() : market;
    query.max_hf = number ? QString::number(hf) : QString();
    query.sort = sort_->currentData().toString();
    query.hide_bad_debt = hide_bad_->isChecked();
    query.limit = kBorrowersLimit;
    const bool morpho = query.protocol == QLatin1String("morpho");
    if (morpho)
        query.abandoned = show_abandoned_->isChecked() ? QStringLiteral("include") : QStringLiteral("exclude");
    if (amount_ok) {
        const QString text = QString::number(amount, 'f', amount == std::floor(amount) ? 0 : 2);
        if (!morpho || !market.isEmpty())
            query.min_debt = text;
        else if (amount > 0)
            query.min_debt_usd = text; // across markets an amount means USD
        else if (query.sort != QLatin1String("debt_usd"))
            query.min_debt = text; // 0: everything
    }
    asked_min_debt_usd_ = query.min_debt_usd;
    const auto read = [this, query]() {
        query_ = query;
        query_.live = live_->isChecked();
        pane_->show_loading(tr("Reading the ranking…"));
        request();
    };
    if (build_agreed) {
        read();
        return;
    }
    pane_->show_loading(tr("Asking what the server has indexed…"));
    service_->fetch_borrower_index(chain, query.protocol, [this, read](const DefiReply<BorrowerIndex>& r) {
        if (!r.ok) {
            if (live_->isChecked())
                live_failed(r.error);
            else
                pane_->show_error(r.error, [this]() { load(); });
            return;
        }
        if (r.data.ready()) {
            read();
            return;
        }
        QString what = r.data.exists ? tr("The server's borrower index for this network is only partly built.")
                                     : tr("The server has no borrower index for this network yet.");
        if (r.data.building)
            what += QLatin1Char(' ') + tr("A server job is building it now.");
        pane_->show_question(tr("This needs a long scan"),
                             what + QLatin1Char(' ') +
                                 tr("Listing borrowers makes the server read the protocol's whole history on the "
                                    "network: hours and tens of thousands of requests on public nodes. Nothing has "
                                    "been started."),
                             tr("BUILD INDEX AND LOAD"), [this]() { load(true); });
    });
}

void DefiBorrowersPage::request() {
    refresh_timer_.stop();
    in_flight_ = true;
    sent_.start();
    service_->fetch_borrowers(context_.chain, query_, [this](const DefiReply<Borrowers>& r) {
        in_flight_ = false;
        const bool live = query_.live;
        if (!r.ok) {
            if (live)
                live_failed(r.error);
            else
                pane_->show_error(r.error, [this]() { load(); });
            return;
        }
        if (r.data.pending) {
            following_ = false; // the job first
            stack_->setCurrentWidget(job_);
            job_->follow(r.data.job_id);
            return;
        }
        shown_ = r.envelope;
        render(r.data);
        const bool answered_live = live && r.data.live;
        const QString stamp = defi_stamp_text(r.envelope);
        stamp_->setText(answered_live ? tr("Live · %1").arg(stamp) : stamp);
        if (!live)
            return;
        if (!answered_live) {
            // An older server takes no notice of the parameter: what it sent is an ordinary ranking.
            end_live();
            live_warning_->setText(tr("⚠ This server has no live view: the ranking shown is not live and is not "
                                      "refreshed."));
            live_warning_->setToolTip({});
            live_warning_->show();
            return;
        }
        show_audit(*r.data.live);
        following_ = true;
        // One period from request to request; a server slower than that is left alone as long again.
        const qint64 took = sent_.elapsed();
        refresh_due_.setRemainingTime(took < live_interval_ms_ ? live_interval_ms_ - took : took);
        schedule_refresh();
    });
}

bool DefiBorrowersPage::on_screen() const {
    return isVisible() && !window()->isMinimized();
}

void DefiBorrowersPage::schedule_refresh() {
    if (following_ && !in_flight_ && on_screen())
        refresh_timer_.start(static_cast<int>(std::max<qint64>(0, refresh_due_.remainingTime())));
}

void DefiBorrowersPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    schedule_refresh();
}

void DefiBorrowersPage::hideEvent(QHideEvent* event) {
    refresh_timer_.stop(); // nothing is asked while nobody is looking
    QWidget::hideEvent(event);
}

void DefiBorrowersPage::end_live() {
    refresh_timer_.stop();
    following_ = false;
    const QSignalBlocker block(live_);
    live_->setChecked(false);
}

void DefiBorrowersPage::live_unticked() {
    refresh_timer_.stop();
    following_ = false;
    live_note_->hide();
    live_warning_->hide();
    const bool rows_shown = stack_->currentWidget() == pane_ && pane_->content_shown();
    if (rows_shown)
        stamp_->setText(defi_stamp_text(shown_));
    // A live request or its job is on the way: not wanted any more.
    if (query_.live && (in_flight_ || stack_->currentWidget() == job_)) {
        service_->cancel(DefiService::Slot::Borrowers);
        in_flight_ = false;
        job_->stop();
        if (!rows_shown) {
            stack_->setCurrentWidget(pane_);
            pane_->show_empty(tr("Live is off"), tr("Press LOAD for the ranking."));
        }
    }
}

void DefiBorrowersPage::live_failed(const DefiError& error) {
    end_live();
    live_note_->hide();
    if (stack_->currentWidget() == pane_ && pane_->content_shown()) {
        // The rows stay, said for what they are.
        stamp_->setText(defi_stamp_text(shown_));
        live_warning_->setText(tr("⚠ Live stopped: %1 · the rows shown are from block %2. Tick Live to start again.")
                                   .arg(defi_error_text(error), QLocale(QLocale::English).toString(shown_.block)));
        live_warning_->setToolTip(error.message);
        live_warning_->show();
        return;
    }
    pane_->show_error(error, [this]() {
        const QSignalBlocker block(live_);
        live_->setChecked(true);
        load();
    });
}

void DefiBorrowersPage::show_audit(const LiveInfo& live) {
    const bool mismatched = live.mismatches > 0 || live.mismatches_total.value_or(0) > 0;
    const QString details = tr("First snapshot at block %1 · %2 accounts read again for this answer, in %3 ms · since "
                               "the snapshot %4 checked against the contracts, %5 mismatches")
                                .arg(format_count(live.snapshot_block), format_count(live.refreshed),
                                     format_count(live.refresh_ms), format_count(live.checked_total),
                                     format_count(live.mismatches_total));
    live_note_->setVisible(!mismatched);
    live_warning_->setVisible(mismatched);
    if (!mismatched) {
        live_note_->setText(tr("Audit: %1 checked, 0 mismatches").arg(format_count(live.checked)));
        live_note_->setToolTip(details);
        return;
    }
    live_warning_->setText(
        tr("⚠ Audit: %1 checked, %2 differ from the contracts (%3 even after reading them again) · %4 mismatches "
           "since the first snapshot")
            .arg(format_count(live.checked))
            .arg(live.mismatches)
            .arg(live.unresolved)
            .arg(format_count(live.mismatches_total)));
    live_warning_->setToolTip(live.mismatched.isEmpty() ? details
                                                        : details + QLatin1Char('\n') +
                                                              live.mismatched.join(QLatin1Char('\n')));
}

void DefiBorrowersPage::fetch_spokes() {
    if (protocol_->currentData().toString() != QLatin1String("aave-v4") || spoke_->count() > 1)
        return;
    // Without this list the picker is filled from the rows, so a failure is not reported.
    service_->fetch_spokes(context_.chain, [this](const DefiReply<QVector<AaveSpoke>>& r) {
        for (const AaveSpoke& spoke : r.data)
            add_spoke(spoke.address, spoke.name);
    });
}

void DefiBorrowersPage::add_spoke(const QString& address, const QString& name) {
    if (address.isEmpty() || spoke_->findData(address, Qt::UserRole, Qt::MatchFixedString) >= 0)
        return;
    spoke_->addItem(name.isEmpty() ? address.left(10) + QStringLiteral("…") : name, address);
}

void DefiBorrowersPage::render(const Borrowers& list) {
    job_->stop();
    const bool morpho = list.protocol == QLatin1String("morpho");
    const bool v4 = list.protocol == QLatin1String("aave-v4");
    // A live refresh leaves the user where they were: same scroll position and selected account.
    const bool keep_view = query_.live && table_->rowCount() > 0;
    const int scrolled_down = table_->verticalScrollBar()->value();
    const int scrolled_across = table_->horizontalScrollBar()->value();
    QString selected;
    if (keep_view) {
        const QModelIndexList rows = table_->selectionModel()->selectedRows();
        if (!rows.isEmpty())
            selected = table_->item(rows.first().row(), 0)->data(Qt::UserRole).toString();
    }
    table_->horizontalHeaderItem(5)->setText(v4 ? tr("Spoke") : tr("Market"));
    table_->horizontalHeaderItem(2)->setText(morpho ? tr("Debt (loan token)") : tr("Debt $"));
    table_->horizontalHeaderItem(4)->setText(morpho ? tr("Collateral (in loan token)") : tr("Collateral $"));
    // Aave's debt is in USD already; the market and its terms are Morpho's.
    for (const int column : {3, 6})
        table_->setColumnHidden(column, !morpho);
    table_->setColumnHidden(5, !morpho && !v4);
    table_->horizontalHeader()->setStretchLastSection(false);

    QStringList parts;
    parts << (v4 ? tr("%1 shown of %2 matching, %3 debtors (a wallet counts once per spoke)")
                 : tr("%1 shown of %2 matching, %3 debtors"))
                 .arg(list.rows.size())
                 .arg(format_count(list.matching), format_count(list.debtors));
    // What the filters left out is said, so a short list is not read as few debtors.
    if (list.excluded && *list.excluded > 0) {
        const double floor = list.min_debt ? *list.min_debt : list.min_debt_usd.value_or(0);
        const bool in_usd = !list.min_debt || list.filter_unit == QLatin1String("usd");
        const QString at = QLocale(QLocale::English).toString(floor, 'f', floor == std::floor(floor) ? 0 : 2) +
                           QLatin1Char(' ') + (in_usd ? QStringLiteral("USD") : tr("loan token"));
        parts << tr("%1 small debts left out (under %2)").arg(format_count(list.excluded), at);
    }
    // A server without the newer filters takes no notice of them.
    if (!asked_min_debt_usd_.isEmpty() &&
        (list.filter_default || !list.min_debt_usd || *list.min_debt_usd != asked_min_debt_usd_.toDouble()))
        parts << tr("⚠ this server cannot filter by USD yet: the limit was not applied");
    if (list.excluded_unpriced && *list.excluded_unpriced > 0)
        parts << tr("%1 debts without a USD price left out").arg(format_count(list.excluded_unpriced));
    const bool abandoned_shown = std::any_of(list.rows.cbegin(), list.rows.cend(),
                                             [](const Borrower& b) { return b.abandoned; });
    const bool abandoned_left_out = list.excluded_abandoned && *list.excluded_abandoned > 0;
    if (abandoned_left_out)
        parts << tr("%1 debts in abandoned markets left out").arg(format_count(list.excluded_abandoned));
    if (list.excluded_bad_debt && *list.excluded_bad_debt > 0)
        parts << tr("%1 bad debts hidden").arg(format_count(list.excluded_bad_debt));
    else if (list.bad_debtors && *list.bad_debtors > 0)
        parts << tr("%1 with bad debt").arg(format_count(list.bad_debtors));
    if (list.unreadable && *list.unreadable > 0)
        parts << tr("%1 accounts could not be read and are missing").arg(format_count(list.unreadable));
    if (list.index_block)
        parts << tr("accounts known up to block %1").arg(format_count(list.index_block));
    parts << (v4 ? tr("click a row to open the wallet (Aave v4 positions are not listed there yet)")
                 : tr("click a row to open the wallet"));
    QString summary = parts.join(QStringLiteral(" · "));
    if (abandoned_left_out || abandoned_shown)
        summary += QLatin1Char('\n') +
                   tr("Abandoned: the market is fully lent out and unused, so its debt grows only on paper.");
    summary_->setText(summary);
    summary_->setToolTip(list.unreadable_error);

    if (list.rows.isEmpty()) {
        table_->setRowCount(0);
        pane_->show_empty(tr("No borrower matches"), tr("Raise the health factor limit, or leave it empty."));
        stack_->setCurrentWidget(pane_);
        return;
    }
    defi_begin_fill(table_, static_cast<int>(list.rows.size()));
    int row = 0;
    for (const Borrower& b : list.rows) {
        // A single-market answer may name the market only once, on top.
        const QString market = b.market.isEmpty() ? list.market : b.market;
        // Older servers do not describe the row's market: what the market list said then.
        const QString symbol = b.loan_token.symbol.isEmpty() ? loan_symbols_.value(market) : b.loan_token.symbol;
        const auto money = [&](const OptNum& v, const QString& token) {
            if (!v)
                return dash();
            if (!morpho)
                return format_usd(v);
            const QString amount = *v > 0 && *v < 0.01 ? QStringLiteral("<0.01") : format_compact(v);
            return token.isEmpty() ? amount : amount + QLatin1Char(' ') + token;
        };
        auto* account = defi_text_item(b.user);
        account->setData(Qt::UserRole, b.user + QLatin1Char('|') + (v4 ? b.spoke : market));
        table_->setItem(row, 0, account);
        auto* health = defi_number_item(
            (b.bad_debt ? tr("⚠ bad debt  ") : QString()) + format_two(b.health_factor), b.health_factor);
        if (b.bad_debt) {
            health->setForeground(QColor(ui::colors::DANGER()));
            health->setToolTip(tr("Bad debt: the collateral is worth less than what is owed"));
        }
        table_->setItem(row, 1, health);
        // Collateral is counted in the loan token, at the market's oracle price.
        table_->setItem(row, 2, defi_number_item(money(b.debt_value, symbol), b.debt_value));
        table_->setItem(row, 3, defi_number_item(morpho ? format_usd(b.debt_usd) : dash(), b.debt_usd));
        table_->setItem(row, 4, defi_number_item(money(b.collateral_value, symbol), b.collateral_value));
        const QString collateral = b.collateral_token.symbol;
        QString pair = symbol.isEmpty() || collateral.isEmpty()
                           ? market_names_.value(market, market.left(10) + (market.isEmpty() ? "" : "…"))
                           : symbol + QStringLiteral(" / ") + collateral;
        auto* name = defi_text_item(b.abandoned ? tr("⚠ abandoned · %1").arg(pair) : pair);
        name->setToolTip(market);
        if (b.abandoned) {
            name->setForeground(QColor(ui::colors::WARNING()));
            name->setToolTip(tr("Abandoned: the market is fully lent out and unused, so its debt grows only on paper.") +
                             QLatin1Char('\n') + market);
        }
        if (v4) {
            add_spoke(b.spoke, b.spoke_name);
            name->setText(b.spoke_name.isEmpty() ? b.spoke.left(10) + QStringLiteral("…") : b.spoke_name);
            name->setToolTip(b.spoke);
        }
        table_->setItem(row, 5, name);
        table_->setItem(row, 6, defi_number_item(format_percent(b.lltv), b.lltv));
        ++row;
    }
    defi_end_fill(table_);
    pane_->show_content();
    stack_->setCurrentWidget(pane_);
    if (!keep_view)
        return;
    table_->clearSelection();
    for (int i = 0; !selected.isEmpty() && i < table_->rowCount(); ++i) {
        if (table_->item(i, 0)->data(Qt::UserRole).toString() == selected) {
            table_->selectRow(i);
            break;
        }
    }
    table_->verticalScrollBar()->setValue(scrolled_down);
    table_->horizontalScrollBar()->setValue(scrolled_across);
}

} // namespace fincept::screens
