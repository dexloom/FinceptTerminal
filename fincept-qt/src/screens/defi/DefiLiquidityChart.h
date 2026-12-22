// src/screens/defi/DefiLiquidityChart.h
#pragma once
#include "services/defi/DefiModels.h"

#include <QVector>
#include <QWidget>

namespace fincept::screens {

/// The liquidity map: one bar per price step (equal tick width, so the price axis
/// is logarithmic), its height the value of the tokens held there at the current
/// price. The token0 and token1 parts have their own colours; a marker shows the
/// current price; hovering a bar gives its price range and amounts.
class DefiLiquidityChart : public QWidget {
    Q_OBJECT
  public:
    explicit DefiLiquidityChart(QWidget* parent = nullptr);

    void set_map(const services::defi::LiquidityMap& map, bool inverted);
    void set_inverted(bool inverted);
    /// False when the map has no price or no bins to draw.
    bool drawable() const { return !bars_.isEmpty(); }
    /// Hover as the mouse would (tests / screenshots).
    void hover_at(const QPointF& pos);

    QSize sizeHint() const override { return {720, 320}; }
    QSize minimumSizeHint() const override { return {360, 260}; }

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    struct Bar {
        double lower = 0; ///< price in the shown direction
        double upper = 0;
        double value0 = 0; ///< in the quote token, at the current price
        double value1 = 0;
        services::defi::Amount amount0;
        services::defi::Amount amount1;
    };

    void rebuild();
    QRectF plot_rect() const;
    double x_of(double price, const QRectF& plot) const;

    services::defi::LiquidityMap map_;
    bool inverted_ = false;
    QVector<Bar> bars_;
    double x_min_ = 0; ///< log price
    double x_max_ = 1;
    double value_max_ = 1;
    int hovered_ = -1;
    bool trimmed_ = false;
};

} // namespace fincept::screens
