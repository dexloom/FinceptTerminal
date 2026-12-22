// src/screens/defi/DefiHistoryPanel.cpp
#include "screens/defi/DefiHistoryPanel.h"

#include "screens/defi/DefiJobBox.h"
#include "screens/defi/DefiSeriesChart.h"
#include "services/defi/DefiDecode.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>

namespace fincept::screens {

using namespace fincept::services::defi;

namespace {
/// A node failure under a history also says what history asks of a node.
DefiError defi_history_error(DefiError error, bool pool) {
    const QString plain = defi_plain_reason(error.message);
    if (plain == error.message)
        return error;
    error.message = plain + QLatin1Char(' ') +
                    (pool ? DefiHistoryPanel::tr("History needs a node that serves older logs.")
                          : DefiHistoryPanel::tr("History needs a node that serves older data."));
    error.status = 0; // already a sentence
    return error;
}
} // namespace

DefiHistoryPanel::DefiHistoryPanel(const DefiContext& context, Kind kind, QWidget* parent)
    : QWidget(parent), context_(context), kind_(kind) {
    service_ = new DefiService(context_.config, this);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);

    auto* bar = new QHBoxLayout;
    windows_ = new QButtonGroup(this);
    const std::pair<int, QString> windows[] = {{24, tr("24 H")}, {168, tr("7 D")}, {720, tr("30 D")}};
    for (const auto& [hours, text] : windows) {
        auto* button = new QPushButton(text, this);
        button->setCheckable(true);
        button->setChecked(hours == hours_);
        windows_->addButton(button, hours);
        connect(button, &QPushButton::clicked, this, [this, hours = hours]() { set_window(hours); });
        bar->addWidget(button);
    }
    bar->addStretch();
    stamp_ = defi_label({}, "defiStamp", this);
    bar->addWidget(stamp_);
    v->addLayout(bar);

    auto* charts = new QWidget;
    auto* c = new QVBoxLayout(charts);
    c->setContentsMargins(0, 0, 0, 0);
    c->setSpacing(6);
    main_ = new DefiSeriesChart(DefiSeriesChart::Lines, charts);
    c->addWidget(main_, 3);
    if (kind_ == Pool) {
        // Its own chart: one value axis each.
        volume_ = new DefiSeriesChart(DefiSeriesChart::Bars, charts);
        c->addWidget(volume_, 2);
    }
    stack_ = new QStackedWidget(this);
    pane_ = new DefiStatePane(charts, context_, stack_);
    job_ = new DefiJobBox(context_, stack_);
    stack_->addWidget(pane_);
    stack_->addWidget(job_);
    stack_->setMinimumHeight(kind_ == Pool ? 340 : 230);
    v->addWidget(stack_, 1);
    note_ = defi_label({}, "defiStamp", this);
    note_->setWordWrap(true);
    v->addWidget(note_);

    connect(job_, &DefiJobBox::finished, this, [this]() { load(true); });
    connect(job_, &DefiJobBox::cancelled, this, [this]() {
        stack_->setCurrentWidget(pane_);
        pane_->show_empty(tr("Cancelled"), tr("Press a time window to ask again."));
    });
    connect(job_, &DefiJobBox::failed, this, [this](const DefiError& error) {
        stack_->setCurrentWidget(pane_);
        pane_->show_error(defi_history_error(error, kind_ == Pool), [this]() { load(); });
    });
}

void DefiHistoryPanel::set_subject(int chain, const QString& subject) {
    if (subject == subject_ && chain == context_.chain && !subject.isEmpty())
        return;
    context_.chain = chain;
    subject_ = subject;
    service_->cancel(DefiService::Slot::History);
    job_->stop();
    job_->forget_refusal();
    history_ = {};
    stamp_->clear();
    note_->clear();
    stack_->setCurrentWidget(pane_);
    pane_->show_empty(tr("Not loaded"), QString());
    wanted_ = !subject_.isEmpty();
    if (wanted_ && isVisible())
        load();
}

void DefiHistoryPanel::set_unavailable(const QString& title, const QString& why) {
    set_subject(context_.chain, QString());
    pane_->show_empty(title, why);
}

void DefiHistoryPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (wanted_)
        load();
}

void DefiHistoryPanel::set_window(int hours) {
    hours_ = hours;
    if (auto* button = windows_->button(hours))
        button->setChecked(true);
    if (subject_.isEmpty())
        return;
    wanted_ = true;
    if (isVisible())
        load();
}

void DefiHistoryPanel::set_inverted(bool inverted) {
    if (inverted == inverted_)
        return;
    inverted_ = inverted;
    if (!history_.points.isEmpty())
        render();
}

void DefiHistoryPanel::load(bool same_window) {
    if (subject_.isEmpty())
        return;
    wanted_ = false;
    service_->cancel(DefiService::Slot::History);
    job_->stop();
    if (!same_window) {
        // A finished job is asked for with the window it was made for.
        to_ = QDateTime::currentSecsSinceEpoch();
        from_ = to_ - hours_ * 3600;
    }
    history_ = {};
    stamp_->clear();
    note_->clear();
    stack_->setCurrentWidget(pane_);
    pane_->show_loading(tr("Reading the history…"));
    const QString interval = hours_ > 168 ? QStringLiteral("1d") : QStringLiteral("1h");
    service_->fetch_history(context_.chain, subject_, from_, to_, interval, [this](const DefiReply<History>& r) {
        if (!r.ok) {
            pane_->show_error(defi_history_error(r.error, kind_ == Pool), [this]() { load(); });
            return;
        }
        if (r.data.pending) {
            stack_->setCurrentWidget(job_);
            job_->follow(r.data.job_id);
            return;
        }
        history_ = r.data;
        stamp_->setText(defi_stamp_text(r.envelope));
        render();
    });
}

void DefiHistoryPanel::render() {
    if (history_.points.isEmpty()) {
        pane_->show_empty(tr("No history"), tr("The server has nothing for this window."));
        return;
    }
    const bool daily = history_.interval == QLatin1String("1d");
    DefiSeriesChart::Data main;
    for (const HistoryPoint& p : std::as_const(history_.points))
        main.times << p.ts;

    if (kind_ == Rates) {
        DefiSeriesChart::Series supply{tr("Supply APY"), {}};
        DefiSeriesChart::Series borrow{tr("Borrow APY"), {}};
        for (const HistoryPoint& p : std::as_const(history_.points)) {
            supply.values << p.supply_apy;
            borrow.values << p.borrow_apy;
            QStringList tip = {tr("Supply APY %1").arg(format_percent(p.supply_apy)),
                               tr("Borrow APY %1").arg(format_percent(p.borrow_apy)),
                               tr("Utilisation %1").arg(format_percent(p.utilisation))};
            if (p.partial)
                tip << tr("not finished yet");
            main.tips << tip;
        }
        main.series = {supply, borrow};
        main.caption = daily ? tr("APY, by day") : tr("APY, by hour");
        main.format = [](double v) { return format_percent(v); };
        main_->set_data(main);
    } else {
        // Inverted, the highest price is one over the lowest.
        const auto one_over = [](const OptNum& v) { return v && *v > 0 ? OptNum(1.0 / *v) : std::nullopt; };
        const bool inverted = inverted_;
        const Token& quote = inverted ? history_.token0 : history_.token1;
        DefiSeriesChart::Series price{tr("Price"), {}};
        DefiSeriesChart::Series traded{tr("Volume"), {}};
        DefiSeriesChart::Data volume;
        volume.times = main.times;
        for (const HistoryPoint& p : std::as_const(history_.points)) {
            const OptNum open = inverted ? one_over(p.open) : p.open;
            const OptNum high = inverted ? one_over(p.low) : p.high;
            const OptNum low = inverted ? one_over(p.high) : p.low;
            const OptNum close = inverted ? one_over(p.close) : p.close;
            price.values << close;
            main.high << high;
            main.low << low;
            QStringList tip;
            if (close)
                tip << tr("open %1").arg(format_price(open)) << tr("high %1").arg(format_price(high))
                    << tr("low %1").arg(format_price(low)) << tr("close %1").arg(format_price(close));
            else
                tip << tr("no swaps");
            const OptNum amount = inverted ? p.volume0 : p.volume1;
            traded.values << amount;
            const QString volume_line = tr("volume %1 %2").arg(format_compact(amount), quote.symbol);
            if (p.partial)
                tip << tr("not finished yet");
            main.tips << tip;
            volume.tips << QStringList{volume_line};
        }
        main.series = {price};
        main.from_zero = false;
        main.format = [](double v) { return format_price(v); };
        const QString unit = price_unit(history_.token0.symbol, history_.token1.symbol, inverted);
        main.caption = tr("Price in %1: close, with the low–high range").arg(unit);
        volume.series = {traded};
        volume.caption = daily ? tr("Volume per day, in %1").arg(quote.symbol)
                               : tr("Volume per hour, in %1").arg(quote.symbol);
        volume.format = [](double v) { return format_compact(v); };
        main_->set_data(main);
        volume_->set_data(volume);
    }
    QStringList notes;
    if (!history_.state_complete)
        notes << tr("The server could not read part of this window: those values are blank.")
              << history_.notes;
    note_->setText(notes.join(QLatin1Char(' ')));
    pane_->show_content();
}

} // namespace fincept::screens
