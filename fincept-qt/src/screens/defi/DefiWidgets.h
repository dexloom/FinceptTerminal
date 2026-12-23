// src/screens/defi/DefiWidgets.h
//
// Pieces the DeFi tabs share: the loading / empty / error pane, the "which
// block is this" line and the table helpers.
#pragma once
#include "services/defi/DefiService.h"
#include "ui/widgets/EmptyState.h"

#include <QLabel>
#include <QStackedWidget>
#include <QTableWidget>

#include <functional>

namespace fincept::screens {

/// What every DeFi tab is given by the screen.
struct DefiContext {
    services::defi::DefiService::ConfigProvider config;
    int chain = 1;
    QStringList protocols; ///< what /chains lists for the chain; empty = not known, offer everything
    std::function<void()> open_server_settings;
    std::function<void(const QString&)> open_wallet;
};

/// Whether the chain offers `protocol` ("uniswap", "curve", "aave-v3", "aave-v4", "morpho").
inline bool defi_offers(const QStringList& protocols, const char* protocol) {
    return protocols.isEmpty() || protocols.contains(QLatin1String(protocol));
}

/// A content widget with its designed states in front of it.
class DefiStatePane : public QStackedWidget {
    Q_OBJECT
  public:
    DefiStatePane(QWidget* content, const DefiContext& context, QWidget* parent = nullptr);

    void show_content();
    void show_loading(const QString& what);
    void show_empty(const QString& title, const QString& message);
    /// A question before something costly: `action` does it.
    void show_question(const QString& title, const QString& message, const QString& action,
                       std::function<void()> on_action);
    /// The error (or "server not running") state; RETRY calls `retry`.
    void show_error(const services::defi::DefiError& error, std::function<void()> retry);
    bool content_shown() const;

  private:
    QWidget* content_ = nullptr;
    ui::EmptyState* state_ = nullptr;
    std::function<void()> retry_;
};

/// `symbol`, followed by the start of the token's address when another row of the list has the
/// same symbol (a bridged and a native USDC are both "USDC").
template <class Rows> QString defi_asset_name(const Rows& rows, const QString& symbol, const QString& asset) {
    int same = 0;
    for (const auto& row : rows)
        same += row.symbol == symbol;
    return same > 1 && !asset.isEmpty() ? symbol + QStringLiteral(" (") + asset.left(6) + QStringLiteral("…)") : symbol;
}

/// What a node or coverage failure means, in words; `message` unchanged when it is none of those.
QString defi_plain_reason(const QString& message);
/// One error as a sentence (for places too small for a whole state).
QString defi_error_text(const services::defi::DefiError& error);

/// "Block 26,685,430 · 19 s old · read from the node" — or "… · cached".
QString defi_stamp_text(const services::defi::Envelope& envelope);
QLabel* defi_label(const QString& text, const char* object_name, QWidget* parent = nullptr);

/// A read-only, sortable table in the order rows are added until a header is clicked.
QTableWidget* defi_table(const QStringList& headers, QWidget* parent = nullptr);
/// Before / after filling: sorting off while rows are added, the user's sort kept.
void defi_begin_fill(QTableWidget* table, int rows);
void defi_end_fill(QTableWidget* table);
/// A text cell (sorted as text).
QTableWidgetItem* defi_text_item(const QString& text);
/// A number cell: sorted by `value`; unknown sorts last either way.
QTableWidgetItem* defi_number_item(const QString& text, const services::defi::OptNum& value);
/// A cell listing warnings / errors in the warning colour.
QTableWidgetItem* defi_warning_item(const QStringList& warnings, const QStringList& errors);
/// Tall enough for every row (for tables inside a scrolling page).
void defi_fit_height(QTableWidget* table);

} // namespace fincept::screens
