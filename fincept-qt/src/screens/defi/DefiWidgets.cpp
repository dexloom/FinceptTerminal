// src/screens/defi/DefiWidgets.cpp
#include "screens/defi/DefiWidgets.h"

#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QHeaderView>
#include <QLocale>

namespace fincept::screens {

namespace {
/// EmptyState lays its column out at the label's narrow size hint but sizes it for the full
/// width, which cuts a long sentence off: give the sentence its width and height outright.
void defi_hold_sentence(ui::EmptyState* state) {
    constexpr int kWidth = 440;
    if (auto* sentence = state->findChild<QLabel*>(QStringLiteral("feEsText"))) {
        sentence->setMinimumSize(0, 0);
        sentence->setMinimumWidth(kWidth);
        sentence->ensurePolished();
        sentence->setMinimumHeight(sentence->heightForWidth(kWidth));
    }
}
} // namespace

using namespace fincept::services::defi;

namespace {

QString defi_tr(const char* text) {
    return QCoreApplication::translate("fincept::screens::DefiScreen", text);
}

class DefiNumberItem : public QTableWidgetItem {
  public:
    DefiNumberItem(const QString& text, const OptNum& value) : QTableWidgetItem(text), value_(value) {
        setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    bool operator<(const QTableWidgetItem& other) const override {
        const auto* o = dynamic_cast<const DefiNumberItem*>(&other);
        if (!o)
            return QTableWidgetItem::operator<(other);
        if (value_ && o->value_)
            return *value_ < *o->value_;
        if (value_.has_value() == o->value_.has_value())
            return false;
        // Unknown goes to the bottom in both directions.
        const bool descending =
            tableWidget() && tableWidget()->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder;
        return value_.has_value() != descending;
    }

  private:
    OptNum value_;
};

} // namespace

DefiStatePane::DefiStatePane(QWidget* content, const DefiContext& context, QWidget* parent)
    : QStackedWidget(parent), content_(content) {
    state_ = new ui::EmptyState(this);
    addWidget(state_);
    addWidget(content_);
    connect(state_, &ui::EmptyState::primary_clicked, this, [this]() {
        // A copy: the retry replaces the state, and with it retry_.
        if (const auto retry = retry_)
            retry();
    });
    connect(state_, &ui::EmptyState::secondary_clicked, this, [open = context.open_server_settings]() {
        if (open)
            open();
    });
}

void DefiStatePane::show_content() {
    setCurrentWidget(content_);
}

bool DefiStatePane::content_shown() const {
    return currentWidget() == content_;
}

void DefiStatePane::show_loading(const QString& what) {
    ui::EmptyState::Spec spec;
    spec.glyph = QStringLiteral("…");
    spec.title = what;
    spec.message = defi_tr("A first read from the chain can take up to 10 seconds.");
    spec.illustration = true;
    spec.illustration_shape = ui::LoadingSkeleton::Shape::Table;
    retry_ = nullptr;
    state_->apply(spec);
    defi_hold_sentence(state_);
    setCurrentWidget(state_);
}

void DefiStatePane::show_empty(const QString& title, const QString& message) {
    retry_ = nullptr;
    state_->apply(ui::EmptyState::no_data_spec(title, message));
    defi_hold_sentence(state_);
    setCurrentWidget(state_);
}

void DefiStatePane::show_error(const DefiError& error, std::function<void()> retry) {
    retry_ = std::move(retry);
    ui::EmptyState::Spec spec;
    if (error.unreachable) {
        spec = ui::EmptyState::error_spec(
            defi_tr("No answer from %1. Start the DeFi data server (the dataserver program, configured with "
                    "role = \"defi\" and bound to that address), or point the terminal at a running one under "
                    "SERVER above.")
                .arg(error.server_url),
            defi_tr("DeFi server not reachable"), defi_tr("RETRY"), error.message);
    } else {
        spec = ui::EmptyState::error_spec(defi_error_text(error), defi_tr("Could not load"), defi_tr("RETRY"));
    }
    spec.secondary = defi_tr("SERVER SETTINGS");
    state_->apply(spec);
    defi_hold_sentence(state_);
    setCurrentWidget(state_);
}

void DefiStatePane::show_question(const QString& title, const QString& message, const QString& action,
                                  std::function<void()> on_action) {
    retry_ = std::move(on_action);
    ui::EmptyState::Spec spec = ui::EmptyState::error_spec(message, title, action);
    state_->apply(spec);
    defi_hold_sentence(state_);
    setCurrentWidget(state_);
}

QString defi_plain_reason(const QString& message) {
    const auto says = [&message](const char* part) {
        return message.contains(QLatin1String(part), Qt::CaseInsensitive);
    };
    if (says("Morpho API") && says("not covered"))
        return defi_tr("Morpho's API does not cover this network and the server has not built its own list, so "
                       "none is available here.");
    if (says("sort must be hf or debt"))
        return defi_tr("This server cannot order by USD debt yet. Choose another order.");
    // The server's node failures read "provider <name> <what>: …".
    if (says("throttled"))
        return defi_tr("The node the server reads this network through is limiting requests at the moment. Wait "
                       "a minute and try again.");
    if (says("quota exhausted"))
        return defi_tr("The node the server reads this network through has used up its allowance for now. Try "
                       "again later.");
    if (says("capability limit"))
        return defi_tr("The node the server uses for this network cannot answer this: it reaches too far back or "
                       "asks for too much at once.");
    if (says("transport error"))
        return defi_tr("The server could not reach its node for this network. Try again.");
    return message;
}

QString defi_error_text(const DefiError& error) {
    if (error.unreachable)
        return defi_tr("No answer from the DeFi server at %1.").arg(error.server_url);
    if (error.status == 401 || error.status == 403)
        return defi_tr("The server refused the request (HTTP %1): %2. Check the token under SERVER above.")
            .arg(error.status)
            .arg(error.message);
    const QString plain = defi_plain_reason(error.message);
    if (plain != error.message)
        return plain;
    if (error.status > 0)
        return QStringLiteral("HTTP %1: %2").arg(error.status).arg(error.message);
    return error.message;
}

QString defi_stamp_text(const Envelope& envelope) {
    QString age = defi_tr("age unknown");
    if (envelope.age_s) {
        const qint64 s = *envelope.age_s;
        age = s < 120     ? defi_tr("%1 s old").arg(s)
              : s < 7200 ? defi_tr("%1 min old").arg(s / 60)
                          : defi_tr("%1 h old").arg(s / 3600);
    }
    return defi_tr("Block %1 · %2 · %3")
        .arg(QLocale(QLocale::English).toString(envelope.block), age,
             envelope.cached ? defi_tr("cached") : defi_tr("not cached"));
}

QLabel* defi_label(const QString& text, const char* object_name, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QLatin1String(object_name));
    label->setTextFormat(Qt::PlainText);
    return label;
}

QTableWidget* defi_table(const QStringList& headers, QWidget* parent) {
    auto* table = new QTableWidget(0, static_cast<int>(headers.size()), parent);
    table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    table->setSortingEnabled(true);
    return table;
}

void defi_begin_fill(QTableWidget* table, int rows) {
    table->setSortingEnabled(false);
    table->clearContents();
    table->setRowCount(rows);
}

void defi_end_fill(QTableWidget* table) {
    table->setSortingEnabled(true);
}

QTableWidgetItem* defi_text_item(const QString& text) {
    auto* item = new QTableWidgetItem(text.isEmpty() ? dash() : text);
    item->setToolTip(item->text());
    return item;
}

QTableWidgetItem* defi_number_item(const QString& text, const OptNum& value) {
    return new DefiNumberItem(text, value);
}

QTableWidgetItem* defi_warning_item(const QStringList& warnings, const QStringList& errors) {
    QStringList all;
    for (const QString& w : warnings)
        all << QString(w).replace(QLatin1Char('_'), QLatin1Char(' '));
    all += errors;
    auto* item = new QTableWidgetItem(all.isEmpty() ? QString() : QStringLiteral("⚠ ") + all.join(QStringLiteral(", ")));
    if (!all.isEmpty()) {
        item->setForeground(QColor(errors.isEmpty() ? ui::colors::WARNING() : ui::colors::DANGER()));
        item->setToolTip(all.join(QLatin1Char('\n')));
    }
    return item;
}

void defi_fit_height(QTableWidget* table) {
    table->resizeRowsToContents();
    int height = table->horizontalHeader()->sizeHint().height() + 2 * table->frameWidth();
    for (int row = 0; row < table->rowCount(); ++row)
        height += table->rowHeight(row);
    // Room for a horizontal scroll bar on a narrow panel.
    table->setFixedHeight(height + 14);
}

} // namespace fincept::screens
