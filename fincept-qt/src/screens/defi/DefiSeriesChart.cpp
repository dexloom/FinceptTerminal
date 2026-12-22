// src/screens/defi/DefiSeriesChart.cpp
#include "screens/defi/DefiSeriesChart.h"

#include "ui/theme/Theme.h"

#include <QDateTime>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::screens {

using fincept::services::defi::OptNum;

namespace {
/// A round step (1, 2 or 5 × 10ⁿ) giving about `count` gridlines over `span`.
double defi_series_step(double span, int count) {
    const double raw = span / count;
    const double base = std::pow(10.0, std::floor(std::log10(raw)));
    for (const double m : {1.0, 2.0, 5.0}) {
        if (raw <= m * base)
            return m * base;
    }
    return 10 * base;
}

QString defi_time_label(qint64 ts, bool with_hour) {
    const QDateTime t = QDateTime::fromSecsSinceEpoch(ts);
    return QLocale(QLocale::English).toString(t, with_hour ? QStringLiteral("d MMM HH:mm") : QStringLiteral("d MMM"));
}
} // namespace

DefiSeriesChart::DefiSeriesChart(Kind kind, QWidget* parent) : QWidget(parent), kind_(kind) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, [this]() { update(); });
}

void DefiSeriesChart::set_data(const Data& data) {
    data_ = data;
    hovered_ = -1;
    setAccessibleName(data_.caption);
    update();
}

QRectF DefiSeriesChart::plot_rect() const {
    const QFontMetrics fm(ui::fonts::font(-3));
    const double left = 16 + fm.horizontalAdvance(QStringLiteral("0.000888888"));
    const double top = fm.height() + 10;
    return {left, top, std::max(10.0, width() - left - 12), std::max(10.0, height() - top - fm.height() - 10)};
}

double DefiSeriesChart::x_of(int index, const QRectF& plot) const {
    // Equal slots: every point is one hour or one day.
    const int n = static_cast<int>(data_.times.size());
    return plot.left() + (index + 0.5) * plot.width() / std::max(1, n);
}

void DefiSeriesChart::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QColor surface(ui::colors::BG_SURFACE());
    p.fillRect(rect(), surface);
    p.setFont(ui::fonts::font(-3));
    const QFontMetrics fm(p.font());
    const int line = fm.height();
    const QRectF plot = plot_rect();
    const int n = static_cast<int>(data_.times.size());

    // Caption, then a legend when there is more than one series.
    double x = 8;
    p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
    p.drawText(QPointF(x, 4 + fm.ascent()), data_.caption);
    x += fm.horizontalAdvance(data_.caption) + 20;
    if (data_.series.size() > 1) {
        for (int i = 0; i < data_.series.size(); ++i) {
            p.fillRect(QRectF(x, 4 + (line - 10) / 2.0, 10, 10), ui::colors::chart_color(i));
            p.setPen(QColor(ui::colors::TEXT_PRIMARY()));
            p.drawText(QPointF(x + 15, 4 + fm.ascent()), data_.series.at(i).name);
            x += 15 + fm.horizontalAdvance(data_.series.at(i).name) + 18;
        }
    }

    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    const auto take = [&low, &high](const QVector<OptNum>& values) {
        for (const OptNum& v : values) {
            if (v) {
                low = std::min(low, *v);
                high = std::max(high, *v);
            }
        }
    };
    for (const Series& s : std::as_const(data_.series))
        take(s.values);
    take(data_.low);
    take(data_.high);
    if (n == 0 || low > high) {
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(plot, Qt::AlignCenter, tr("Nothing to draw in this window."));
        return;
    }
    if (data_.from_zero) {
        low = 0;
        high = high > 0 ? high * 1.05 : 1;
    } else {
        const double pad = high > low ? (high - low) * 0.08 : std::max(std::abs(high) * 0.01, 1e-12);
        low -= pad;
        high += pad;
    }
    const auto y_of = [&](double v) { return plot.bottom() - (v - low) / (high - low) * plot.height(); };

    const double step = defi_series_step(high - low, kind_ == Bars ? 2 : 4);
    for (double v = std::ceil(low / step) * step; v <= high; v += step) {
        const double y = y_of(v);
        p.setPen(QPen(QColor(ui::colors::BORDER_DIM()), 1));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(QRectF(0, y - line / 2.0, plot.left() - 6, line), Qt::AlignRight | Qt::AlignVCenter,
                   data_.format ? data_.format(v) : QString::number(v));
    }

    const bool hourly = data_.times.last() - data_.times.first() <= 2 * 86400;
    const int labels = std::min(n, std::clamp(int(plot.width() / 150), 2, 7));
    for (int i = 0; i < labels; ++i) {
        const int index = labels == 1 ? 0 : i * (n - 1) / (labels - 1);
        const QString text = defi_time_label(data_.times.at(index), hourly);
        const double w = fm.horizontalAdvance(text);
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(QPointF(std::clamp(x_of(index, plot) - w / 2, 2.0, width() - w - 2), plot.bottom() + 4 + fm.ascent()),
                   text);
    }

    const double slot = plot.width() / n;
    p.setRenderHint(QPainter::Antialiasing);
    if (kind_ == Bars) {
        const QColor color = ui::colors::chart_color(0);
        const auto& values = data_.series.first().values;
        for (int i = 0; i < n && i < values.size(); ++i) {
            if (!values.at(i) || *values.at(i) <= 0)
                continue;
            const double w = std::max(1.0, slot - (slot > 4 ? 2 : 0));
            const double top = std::min(y_of(*values.at(i)), plot.bottom() - 1);
            p.fillRect(QRectF(x_of(i, plot) - w / 2, top, w, plot.bottom() - top), color);
        }
    } else {
        // The low–high range of each step, behind the line.
        QColor band = ui::colors::chart_color(0);
        band.setAlphaF(0.25F);
        for (int i = 0; i < n && i < data_.low.size() && i < data_.high.size(); ++i) {
            if (data_.low.at(i) && data_.high.at(i)) {
                const double w = std::max(1.0, slot - (slot > 4 ? 1 : 0));
                const double top = y_of(*data_.high.at(i));
                p.fillRect(QRectF(x_of(i, plot) - w / 2, top, w, std::max(1.0, y_of(*data_.low.at(i)) - top)), band);
            }
        }
        for (int s = 0; s < data_.series.size(); ++s) {
            const auto& values = data_.series.at(s).values;
            const QColor color = ui::colors::chart_color(s);
            QPainterPath path;
            bool open = false;
            for (int i = 0; i < n && i < values.size(); ++i) {
                if (!values.at(i)) {
                    open = false; // a gap, not a line across it
                    continue;
                }
                const QPointF at(x_of(i, plot), y_of(*values.at(i)));
                const bool alone = !open && (i + 1 >= values.size() || !values.at(i + 1));
                if (alone) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(color);
                    p.drawEllipse(at, 2.5, 2.5);
                } else if (open) {
                    path.lineTo(at);
                } else {
                    path.moveTo(at);
                    open = true;
                }
            }
            p.setPen(QPen(color, 2));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
        }
    }

    if (hovered_ < 0 || hovered_ >= n || hovered_ >= data_.tips.size())
        return;
    const double hx = x_of(hovered_, plot);
    p.setPen(QPen(QColor(ui::colors::TEXT_SECONDARY()), 1, Qt::DashLine));
    p.drawLine(QPointF(hx, plot.top()), QPointF(hx, plot.bottom()));
    // A daily point is a date: the hour would only say where UTC midnight falls here.
    const bool days = n > 1 && data_.times.at(1) - data_.times.at(0) >= 86400;
    const QStringList rows = QStringList{defi_time_label(data_.times.at(hovered_), !days)} + data_.tips.at(hovered_);
    double w = 0;
    for (const QString& row : rows)
        w = std::max<double>(w, fm.horizontalAdvance(row));
    const QSizeF size(w + 16, rows.size() * line + 8);
    double bx = hx + 10;
    if (bx + size.width() > width() - 4)
        bx = hx - 10 - size.width();
    const QRectF box(std::max(4.0, bx), std::max(2.0, std::min(plot.top(), height() - size.height() - 2)), size.width(),
                     size.height());
    p.setPen(QPen(QColor(ui::colors::BORDER_BRIGHT()), 1));
    p.setBrush(QColor(ui::colors::BG_RAISED()));
    p.drawRoundedRect(box, 4, 4);
    p.setPen(QColor(ui::colors::TEXT_PRIMARY()));
    for (int i = 0; i < rows.size(); ++i)
        p.drawText(QPointF(box.left() + 8, box.top() + 4 + i * line + fm.ascent()), rows.at(i));
}

void DefiSeriesChart::hover_at(const QPointF& pos) {
    const QRectF plot = plot_rect();
    const int n = static_cast<int>(data_.times.size());
    int hit = -1;
    if (n > 0 && plot.adjusted(0, 0, 0, 2).contains(pos))
        hit = std::clamp(int((pos.x() - plot.left()) / plot.width() * n), 0, n - 1);
    if (hit != hovered_) {
        hovered_ = hit;
        update();
    }
}

void DefiSeriesChart::mouseMoveEvent(QMouseEvent* event) {
    hover_at(event->position());
}

void DefiSeriesChart::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}

} // namespace fincept::screens
