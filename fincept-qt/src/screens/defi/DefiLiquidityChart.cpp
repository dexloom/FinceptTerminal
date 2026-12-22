// src/screens/defi/DefiLiquidityChart.cpp
#include "screens/defi/DefiLiquidityChart.h"

#include "services/defi/DefiDecode.h"
#include "ui/theme/Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

namespace {

/// Value-axis figure: short, so it never outgrows the margin kept for it.
QString axis_text(double v) {
    if (v >= 1e3 && v < 1e6)
        return QString::number(v / 1e3, 'g', 4) + QLatin1Char('K');
    return fincept::services::defi::format_compact(v);
}

} // namespace

using namespace fincept::services::defi;

namespace {
/// On the full range, bars below this share of the tallest do not widen the view.
constexpr double kDefiTrimShare = 0.002;

/// A round step (1, 2 or 5 × 10ⁿ) giving about `count` gridlines up to `max`.
double defi_nice_step(double max, int count) {
    const double raw = max / count;
    const double base = std::pow(10.0, std::floor(std::log10(raw)));
    for (const double m : {1.0, 2.0, 5.0}) {
        if (raw <= m * base)
            return m * base;
    }
    return 10 * base;
}
} // namespace

DefiLiquidityChart::DefiLiquidityChart(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAccessibleName(tr("Liquidity by price"));
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, [this]() { update(); });
}

void DefiLiquidityChart::set_map(const LiquidityMap& map, bool inverted) {
    map_ = map;
    inverted_ = inverted;
    rebuild();
}

void DefiLiquidityChart::set_inverted(bool inverted) {
    inverted_ = inverted;
    rebuild();
}

void DefiLiquidityChart::rebuild() {
    bars_.clear();
    hovered_ = -1;
    trimmed_ = false;
    value_max_ = 0;
    const double price = map_.price.value_or(0); // token1 per token0
    if (price > 0) {
        for (const Bin& bin : std::as_const(map_.bins)) {
            Bar bar;
            bar.lower = inverted_ ? 1.0 / bin.price_upper : bin.price_lower;
            bar.upper = inverted_ ? 1.0 / bin.price_lower : bin.price_upper;
            bar.amount0 = bin.amount0;
            bar.amount1 = bin.amount1;
            const double a0 = bin.amount0.amount.value_or(0);
            const double a1 = bin.amount1.amount.value_or(0);
            bar.value0 = inverted_ ? a0 : a0 * price;
            bar.value1 = inverted_ ? a1 / price : a1;
            value_max_ = std::max(value_max_, bar.value0 + bar.value1);
            bars_ << bar;
        }
    }
    std::sort(bars_.begin(), bars_.end(), [](const Bar& a, const Bar& b) { return a.lower < b.lower; });
    if (bars_.isEmpty() || value_max_ <= 0) {
        bars_.clear();
        update();
        return;
    }

    const double now = directed_price(map_.price, map_.price_inverse, inverted_).value_or(0);
    double lower = bars_.first().lower;
    double upper = bars_.last().upper;
    if (!map_.range_pct) {
        // The full range spans dozens of orders of magnitude, nearly all of it empty.
        double first = now > 0 ? now : upper;
        double last = now > 0 ? now : lower;
        for (const Bar& bar : std::as_const(bars_)) {
            if (bar.value0 + bar.value1 >= value_max_ * kDefiTrimShare) {
                first = std::min(first, bar.lower);
                last = std::max(last, bar.upper);
            }
        }
        trimmed_ = first > lower || last < upper;
        lower = first;
        upper = last;
    }
    x_min_ = std::log(lower);
    x_max_ = std::log(upper);
    setAccessibleDescription(
        tr("%1 price steps of liquidity from %2 to %3 %4; current price %5")
            .arg(bars_.size())
            .arg(format_price(lower), format_price(upper),
                 price_unit(map_.token0.symbol, map_.token1.symbol, inverted_), format_price(now)));
    update();
}

QRectF DefiLiquidityChart::plot_rect() const {
    const int line = QFontMetrics(ui::fonts::font(-3)).height();
    const double left = 12 + QFontMetrics(ui::fonts::font(-3)).horizontalAdvance(QStringLiteral("888.88M"));
    const double top = line * 3 + 8;
    return {left, top, std::max(10.0, width() - left - 12), std::max(10.0, height() - top - line * 2 - 6)};
}

double DefiLiquidityChart::x_of(double price, const QRectF& plot) const {
    return plot.left() + (std::log(price) - x_min_) / (x_max_ - x_min_) * plot.width();
}

void DefiLiquidityChart::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QColor surface(ui::colors::BG_SURFACE());
    p.fillRect(rect(), surface);
    p.setFont(ui::fonts::font(-3));
    const QFontMetrics fm(p.font());
    const int line = fm.height();

    if (bars_.isEmpty()) {
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, tr("There is no liquidity to draw in this range."));
        return;
    }

    const QColor color0 = ui::colors::chart_color(0);
    const QColor color1 = ui::colors::chart_color(1);
    const QRectF plot = plot_rect();

    // Legend, then what the height means.
    double x = 8;
    const QString names[] = {map_.token0.symbol, map_.token1.symbol};
    const QColor swatches[] = {color0, color1};
    for (int i = 0; i < 2; ++i) {
        p.fillRect(QRectF(x, 4 + (line - 10) / 2.0, 10, 10), swatches[i]);
        p.setPen(QColor(ui::colors::TEXT_PRIMARY()));
        p.drawText(QPointF(x + 15, 4 + fm.ascent()), names[i]);
        x += 15 + fm.horizontalAdvance(names[i]) + 18;
    }
    const QString quote = inverted_ ? map_.token0.symbol : map_.token1.symbol;
    p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
    QString caption = tr("Value held in each price step, in %1 at the current price").arg(quote);
    if (trimmed_)
        caption += tr(" · view trimmed to where liquidity is");
    p.drawText(QPointF(x + 6, 4 + fm.ascent()), fm.elidedText(caption, Qt::ElideRight, int(width() - x - 12)));

    // Grid and value axis.
    const double step = defi_nice_step(value_max_, 4);
    const double top_value = std::ceil(value_max_ / step) * step;
    const auto y_of = [&](double v) { return plot.bottom() - v / top_value * plot.height(); };
    for (int i = 0; i * step <= top_value * 1.0001; ++i) {
        const double y = y_of(i * step);
        p.setPen(QPen(QColor(ui::colors::BORDER_DIM()), 1));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(QRectF(0, y - line / 2.0, plot.left() - 6, line), Qt::AlignRight | Qt::AlignVCenter,
                   axis_text(i * step));
    }

    // Price axis: equal distances are equal ratios.
    const int labels = std::clamp(int(plot.width() / 130), 2, 7);
    for (int i = 0; i < labels; ++i) {
        const double t = labels == 1 ? 0.5 : double(i) / (labels - 1);
        const double price = std::exp(x_min_ + t * (x_max_ - x_min_));
        const QString text = format_price(price);
        const double w = fm.horizontalAdvance(text);
        const double cx = plot.left() + t * plot.width();
        p.setPen(QColor(ui::colors::TEXT_SECONDARY()));
        p.drawText(QPointF(std::clamp(cx - w / 2, 2.0, width() - w - 2), plot.bottom() + 4 + fm.ascent()), text);
    }
    p.drawText(QRectF(plot.left(), plot.bottom() + 4 + line, plot.width(), line), Qt::AlignCenter,
               price_unit(map_.token0.symbol, map_.token1.symbol, inverted_));

    // Bars: a surface gap between neighbours and between the two tokens.
    p.save();
    p.setClipRect(plot.adjusted(0, -1, 0, 1));
    for (int i = 0; i < bars_.size(); ++i) {
        const Bar& bar = bars_.at(i);
        const double left = x_of(bar.lower, plot);
        const double right = x_of(bar.upper, plot);
        if (right < plot.left() || left > plot.right())
            continue;
        const double gap = right - left > 4 ? 1.0 : 0.0;
        const double w = std::max(1.0, right - left - gap);
        if (i == hovered_)
            p.fillRect(QRectF(left, plot.top(), w, plot.height()), ui::colors::overlay_color(0.10));
        double base = plot.bottom();
        for (int side = 0; side < 2; ++side) {
            const double value = side == 0 ? bar.value1 : bar.value0;
            if (value <= 0)
                continue;
            // Never invisible: something held is at least a pixel high.
            const double h = std::max(1.0, value / top_value * plot.height());
            p.fillRect(QRectF(left, base - h, w, h), side == 0 ? color1 : color0);
            base -= h;
            if (side == 0 && bar.value0 > 0)
                base -= 2;
        }
    }
    p.restore();

    // Current price.
    const OptNum now = directed_price(map_.price, map_.price_inverse, inverted_);
    if (now && *now > 0) {
        const double nx = x_of(*now, plot);
        if (nx >= plot.left() - 1 && nx <= plot.right() + 1) {
            p.setPen(QPen(QColor(ui::colors::TEXT_PRIMARY()), 1.5, Qt::DashLine));
            p.drawLine(QPointF(nx, plot.top() - line), QPointF(nx, plot.bottom()));
            const QString text = tr("current %1").arg(format_price(now));
            const double w = fm.horizontalAdvance(text) + 8;
            const double tx = nx + 4 + w > plot.right() ? nx - 4 - w : nx + 4;
            const QRectF box(tx, plot.top() - line - 2, w, line);
            p.fillRect(box, surface);
            p.setPen(QColor(ui::colors::TEXT_PRIMARY()));
            p.drawText(box, Qt::AlignCenter, text);
        }
    }

    if (hovered_ < 0 || hovered_ >= bars_.size())
        return;
    const Bar& bar = bars_.at(hovered_);
    const QStringList rows = {
        QStringLiteral("%1 – %2").arg(format_price(bar.lower), format_price(bar.upper)),
        price_unit(map_.token0.symbol, map_.token1.symbol, inverted_),
        QStringLiteral("%1 %2").arg(format_compact(bar.amount0.amount), map_.token0.symbol),
        QStringLiteral("%1 %2").arg(format_compact(bar.amount1.amount), map_.token1.symbol),
        tr("value ≈ %1 %2").arg(format_compact(bar.value0 + bar.value1), quote),
    };
    double w = 0;
    for (const QString& row : rows)
        w = std::max<double>(w, fm.horizontalAdvance(row));
    const QSizeF size(w + 28, rows.size() * line + 10);
    const double anchor = (x_of(bar.lower, plot) + x_of(bar.upper, plot)) / 2;
    double bx = anchor + 12;
    if (bx + size.width() > width() - 4)
        bx = anchor - 12 - size.width();
    const QRectF box(std::max(4.0, bx), plot.top() + 4, size.width(), size.height());
    p.setPen(QPen(QColor(ui::colors::BORDER_BRIGHT()), 1));
    p.setBrush(QColor(ui::colors::BG_RAISED()));
    p.drawRoundedRect(box, 4, 4);
    for (int i = 0; i < rows.size(); ++i) {
        const double y = box.top() + 5 + i * line;
        if (i == 2 || i == 3)
            p.fillRect(QRectF(box.left() + 8, y + (line - 8) / 2.0, 8, 8), i == 2 ? color0 : color1);
        p.setPen(QColor(i == 1 ? ui::colors::TEXT_SECONDARY() : ui::colors::TEXT_PRIMARY()));
        p.drawText(QPointF(box.left() + (i == 2 || i == 3 ? 20 : 8), y + fm.ascent()), rows.at(i));
    }
}

void DefiLiquidityChart::hover_at(const QPointF& pos) {
    int hit = -1;
    const QRectF plot = plot_rect();
    if (plot.adjusted(0, 0, 0, 2).contains(pos)) {
        for (int i = 0; i < bars_.size(); ++i) {
            if (pos.x() >= x_of(bars_.at(i).lower, plot) && pos.x() < x_of(bars_.at(i).upper, plot)) {
                hit = i;
                break;
            }
        }
    }
    if (hit != hovered_) {
        hovered_ = hit;
        update();
    }
}

void DefiLiquidityChart::mouseMoveEvent(QMouseEvent* event) {
    hover_at(event->position());
}

void DefiLiquidityChart::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}

} // namespace fincept::screens
