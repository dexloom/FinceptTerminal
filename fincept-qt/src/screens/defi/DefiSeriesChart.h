// src/screens/defi/DefiSeriesChart.h
#pragma once
#include "services/defi/DefiModels.h"

#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

namespace fincept::screens {

/// A history over time with ONE value axis: lines (an unset value is a gap), optionally a
/// low–high band behind the first one, or bars. Hovering gives the point's own lines.
class DefiSeriesChart : public QWidget {
    Q_OBJECT
  public:
    enum Kind { Lines, Bars };
    struct Series {
        QString name;
        QVector<services::defi::OptNum> values; ///< one per time
    };
    struct Data {
        QVector<qint64> times; ///< unix seconds, ascending
        QVector<Series> series;
        QVector<services::defi::OptNum> low; ///< band, empty = none
        QVector<services::defi::OptNum> high;
        QVector<QStringList> tips; ///< hover text per time
        QString caption;
        std::function<QString(double)> format; ///< axis figures
        bool from_zero = true;
    };

    explicit DefiSeriesChart(Kind kind, QWidget* parent = nullptr);

    void set_data(const Data& data);
    const Data& data() const { return data_; }
    /// Hover as the mouse would (tests / screenshots).
    void hover_at(const QPointF& pos);

    QSize sizeHint() const override { return {720, kind_ == Bars ? 130 : 230}; }
    QSize minimumSizeHint() const override { return {360, kind_ == Bars ? 120 : 210}; }

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    QRectF plot_rect() const;
    double x_of(int index, const QRectF& plot) const;

    Kind kind_;
    Data data_;
    int hovered_ = -1;
};

} // namespace fincept::screens
