// src/screens/defi/DefiCurveChart.h
#pragma once
#include "services/defi/DefiModels.h"

#include <QWidget>

namespace fincept::screens {

/// A Curve pool: each coin's share against the balanced share, and below it the
/// price impact of swaps sized as a share of the pool's input coin.
class DefiCurveChart : public QWidget {
    Q_OBJECT
  public:
    explicit DefiCurveChart(QWidget* parent = nullptr);

    void set_map(const services::defi::LiquidityMap& map);
    /// Hover as the mouse would (tests / screenshots).
    void hover_at(const QPointF& pos);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    int row_height() const;
    QRectF ladder_rect() const;

    services::defi::LiquidityMap map_;
    int hovered_ = -1;
};

} // namespace fincept::screens
