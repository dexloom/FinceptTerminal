// src/screens/defi/DefiPoolsTab.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QWidget>

class QButtonGroup;
class QScrollArea;
class QStackedWidget;

namespace fincept::screens {

class DefiCurveChart;
class DefiHistoryPanel;
class DefiLiquidityChart;

/// Pools of a pair (or one pool by address / id), the selected pool's liquidity
/// map (Uniswap) or composition and slippage (Curve), and a swap quote.
/// Read-only: a quote is a calculation, not an order.
class DefiPoolsTab : public QWidget {
    Q_OBJECT
  public:
    DefiPoolsTab(const DefiContext& context, QWidget* parent = nullptr);

    /// Drop what is shown and in flight (the chain or the server changed).
    void reset(int chain);

    // The controls' actions, also used to restore state and by tests.
    void find_pools(const QString& token_a, const QString& token_b);
    void open_pool(const QString& id);
    void select_pool(const QString& id);
    void set_range(const QString& range);
    void set_inverted(bool inverted);
    void request_quote(const QString& amount);
    void hover_chart(double x_fraction);
    /// The history view in place of the liquidity map, or back.
    void show_history(bool history);
    /// The next page of the pair's v4 pools.
    void load_more_v4();
    DefiHistoryPanel* history_panel() const { return history_; }

    QString token_a_text() const { return token_a_->currentText(); }
    QString token_b_text() const { return token_b_->currentText(); }
    void set_token_texts(const QString& a, const QString& b);
    QString range() const { return range_; }

  private:
    QWidget* build_query_row();
    QWidget* build_detail();
    void fill_tokens(QComboBox* combo) const;
    QString token_address(const QComboBox* combo) const;
    void on_find();
    void on_open();
    void load_pools(std::function<void()> request);
    void show_pools(const services::defi::DefiReply<services::defi::PoolList>& reply);
    void fill_table();
    void on_row_selected();
    void show_pool(const services::defi::Pool& pool);
    void update_notes();
    void set_history_subject(const services::defi::Pool& pool);
    void fill_coins(const services::defi::Pool& pool);
    void load_liquidity();
    void show_liquidity(const services::defi::LiquidityMap& map);
    void show_curve(const services::defi::LiquidityMap& map);
    void update_direction_button();
    void render_depth();
    void clear_quote();
    bool is_curve() const;
    const services::defi::Pool* selected_pool() const;
    const services::defi::Pool* two_token_pool() const;

    DefiContext context_;
    services::defi::DefiService* service_ = nullptr;
    std::function<void()> retry_pools_; ///< the last pool request, for RETRY

    QComboBox* token_a_ = nullptr;
    QComboBox* token_b_ = nullptr;
    QLineEdit* pool_id_ = nullptr;
    QLabel* input_error_ = nullptr;
    QLabel* stamp_ = nullptr;
    QLabel* notes_ = nullptr;
    QPushButton* direction_ = nullptr;
    DefiStatePane* pools_pane_ = nullptr;
    QTableWidget* table_ = nullptr;

    QScrollArea* detail_scroll_ = nullptr;
    QWidget* detail_ = nullptr;
    QLabel* pool_title_ = nullptr;
    QLabel* pool_warnings_ = nullptr;
    QLabel* unsupported_ = nullptr;
    QWidget* supported_box_ = nullptr;
    QPushButton* map_view_ = nullptr; ///< liquidity map / composition
    QPushButton* history_view_ = nullptr;
    QWidget* map_box_ = nullptr;
    DefiHistoryPanel* history_ = nullptr;
    QPushButton* more_v4_ = nullptr;
    QString pair_a_; ///< the pair asked for, for further v4 pages
    QString pair_b_;
    int v4_next_ = 0; ///< offset of the next page
    QWidget* range_box_ = nullptr;  ///< Uniswap: ± range buttons
    QButtonGroup* ranges_ = nullptr;
    QWidget* ladder_box_ = nullptr; ///< Curve: the coins the slippage ladder swaps
    QComboBox* ladder_in_ = nullptr;
    QComboBox* ladder_out_ = nullptr;
    QLabel* map_stamp_ = nullptr;
    DefiStatePane* map_pane_ = nullptr;
    QStackedWidget* chart_stack_ = nullptr;
    DefiLiquidityChart* chart_ = nullptr;
    DefiCurveChart* curve_chart_ = nullptr;
    QLabel* depth_ = nullptr;
    QLabel* map_note_ = nullptr;
    QLineEdit* amount_ = nullptr;
    QComboBox* quote_in_ = nullptr;
    QComboBox* quote_out_ = nullptr;
    QLabel* quote_result_ = nullptr;
    QLabel* quote_stamp_ = nullptr;

    services::defi::PoolList pools_;
    std::optional<services::defi::LiquidityMap> depth_map_; ///< behind the depth text
    QString selected_id_;
    QString range_ = QStringLiteral("20");
    bool inverted_ = false;
};

} // namespace fincept::screens
