// src/screens/defi/DefiCurveChart.cpp
#include "screens/defi/DefiCurveChart.h"

#include "services/defi/DefiDecode.h"
#include "ui/theme/Theme.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

using namespace fincept::services::defi;

namespace {
constexpr int kDefiLadderHeight = 190;

QString defi_impact(const OptNum& pct) {
    return pct ? format_percent(*pct / 100.0) : dash();
}
} // namespace

DefiCurveChart::DefiCurveChart(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAccessibleName(tr("Pool composition and slippage"));
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, [this]() { update(); });
}

void DefiCurveChart::set_map(const LiquidityMap& map) {
    map_ = map;
    hovered_ = -1;
    QStringList parts;
    for (const CurveCoin& c : map_.composition)
        parts << tr("%1 %2").arg(c.symbol, c.share_pct ? format_percent(*c.share_pct / 100.0) : dash());
    setAccessibleDescription(parts.join(QStringLiteral(", ")));
    setMinimumHeight(minimumSizeHint().height());
    updateGeometry();
    update();
}

int DefiCurveChart::row_height() const {
    return QFontMetrics(ui::fonts::font(-2)).height() + 8;
}

QSize DefiCurveChart::minimumSizeHint() const {
    return {360, static_cast<int>(map_.composition.size() + 1) * row_height() + kDefiLadderHeight};
}

QSize DefiCurveChart::sizeHint() const {
    return {720, minimumSizeHint().height()};
}

QRectF DefiCurveChart::ladder_rect() const {
    const double top = static_cast<double>(map_.composition.size() + 1) * row_height() + 22;
    return {66, top, std::max(10.0, width() - 82.0), std::max(40.0, height() - top - 40.0)};
}

void DefiCurveChart::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor surface(ui::colors::BG_SURFACE());
    p.fillRect(rect(), surface);
    p.setFont(ui::fonts::font(-2));
    const QFontMetrics fm(p.font());
    const QColor ink(ui::colors::TEXT_PRIMARY());
    const QColor muted(ui::colors::TEXT_SECONDARY());
    const QColor mark = ui::colors::chart_color(1);

    // ── Composition: one bar per coin, the balanced share as a line across them ──
    const int row = row_height();
    double name_w = 0;
    for (const CurveCoin& c : std::as_const(map_.composition))
        name_w = std::max<double>(name_w, fm.horizontalAdvance(c.symbol));
    const double left = name_w + 20;
    const double value_w = fm.horizontalAdvance(QStringLiteral("100.00%  (-99.99)  888.88M")) + 12;
    const double track = std::max(40.0, width() - left - value_w);
    double max_share = map_.balanced_share_pct.value_or(0);
    for (const CurveCoin& c : std::as_const(map_.composition))
        max_share = std::max(max_share, c.share_pct.value_or(0));
    max_share = std::max(max_share * 1.08, 1.0);

    for (int i = 0; i < map_.composition.size(); ++i) {
        const CurveCoin& c = map_.composition.at(i);
        const double y = i * row + 4;
        p.setPen(ink);
        p.drawText(QRectF(8, y, name_w, row - 4), Qt::AlignVCenter | Qt::AlignLeft, c.symbol);
        if (c.share_pct) {
            p.setPen(Qt::NoPen);
            p.setBrush(mark);
            p.drawRoundedRect(QRectF(left, y + 3, std::max(2.0, *c.share_pct / max_share * track), row - 10), 3, 3);
        }
        QString text = c.share_pct ? format_percent(*c.share_pct / 100.0) : dash();
        if (c.deviation_pct)
            text += QStringLiteral("  (%1%2)")
                        .arg(*c.deviation_pct >= 0 ? QStringLiteral("+") : QString(),
                             QString::number(*c.deviation_pct, 'f', 2));
        text += QStringLiteral("  ") + format_compact(c.balance.amount);
        p.setPen(ink);
        p.drawText(QRectF(left + track + 8, y, value_w, row - 4), Qt::AlignVCenter | Qt::AlignLeft, text);
    }
    if (map_.balanced_share_pct && !map_.composition.isEmpty()) {
        const double x = left + *map_.balanced_share_pct / max_share * track;
        const double bottom = map_.composition.size() * row + 2;
        p.setPen(QPen(ink, 1.5, Qt::DashLine));
        p.drawLine(QPointF(x, 2), QPointF(x, bottom));
        p.setPen(muted);
        p.drawText(QPointF(std::min(x - 2, width() - 120.0), bottom + fm.ascent() + 2), tr("balanced"));
    }

    // ── Slippage ladder ──────────────────────────────────────────────────────
    const Slippage& s = map_.slippage;
    const QRectF plot = ladder_rect();
    p.setPen(muted);
    p.drawText(QPointF(8, plot.top() - 8),
               tr("Price impact of swapping %1 for %2, by size (% of the pool's %1)")
                   .arg(s.token_in.symbol, s.token_out.symbol));
    double lo = 0, hi = 0;
    for (const Quote& q : s.quotes) {
        lo = std::min(lo, q.price_impact_pct.value_or(0));
        hi = std::max(hi, q.price_impact_pct.value_or(0));
    }
    if (s.quotes.isEmpty()) {
        p.drawText(plot, Qt::AlignCenter, tr("No slippage ladder was returned."));
        return;
    }
    // An all-but-zero ladder keeps a readable scale.
    hi = std::max(hi, lo + 0.01);
    const auto y_of = [&](double v) { return plot.bottom() - (v - lo) / (hi - lo) * plot.height(); };
    const auto x_of = [&](int i) { return plot.left() + plot.width() * (i + 0.5) / s.quotes.size(); };
    for (int i = 0; i <= 2; ++i) {
        const double v = lo + (hi - lo) * i / 2;
        p.setPen(QPen(QColor(ui::colors::BORDER_DIM()), 1));
        p.drawLine(QPointF(plot.left(), y_of(v)), QPointF(plot.right(), y_of(v)));
        p.setPen(muted);
        p.drawText(QRectF(0, y_of(v) - fm.height() / 2.0, plot.left() - 6, fm.height()),
                   Qt::AlignRight | Qt::AlignVCenter, defi_impact(v));
    }
    double last_label = -1e9;
    bool joined = false;
    QPointF previous;
    for (int i = 0; i < s.quotes.size(); ++i) {
        const QString size = QString::number(s.sizes_pct.value(i), 'g', 4) + QLatin1Char('%');
        const double w = fm.horizontalAdvance(size);
        if (x_of(i) - w / 2 > last_label + 8) {
            p.setPen(muted);
            p.drawText(QPointF(x_of(i) - w / 2, plot.bottom() + fm.ascent() + 6), size);
            last_label = x_of(i) + w / 2;
        }
        const OptNum impact = s.quotes.at(i).price_impact_pct;
        if (!impact) {
            joined = false; // unknown is a gap, not a zero
            continue;
        }
        const QPointF point(x_of(i), y_of(*impact));
        if (joined) {
            p.setPen(QPen(mark, 2));
            p.drawLine(previous, point);
        }
        previous = point;
        joined = true;
    }
    for (int i = 0; i < s.quotes.size(); ++i) {
        const OptNum impact = s.quotes.at(i).price_impact_pct;
        if (!impact)
            continue;
        p.setPen(QPen(surface, 2));
        p.setBrush(mark);
        const double r = i == hovered_ ? 6 : 4;
        p.drawEllipse(QPointF(x_of(i), y_of(*impact)), r, r);
    }

    if (hovered_ < 0 || hovered_ >= s.quotes.size())
        return;
    const Quote& q = s.quotes.at(hovered_);
    QStringList rows = {
        tr("Size %1% of the pool's %2").arg(QString::number(s.sizes_pct.value(hovered_), 'g', 4), s.token_in.symbol),
        tr("in %1 %2").arg(format_compact(q.amount_in.amount), s.token_in.symbol),
        tr("out %1 %2").arg(format_compact(q.amount_out.amount), s.token_out.symbol),
        tr("price impact %1").arg(defi_impact(q.price_impact_pct)),
    };
    if (!q.error.isEmpty())
        rows << q.error;
    double w = 0;
    for (const QString& text : std::as_const(rows))
        w = std::max<double>(w, fm.horizontalAdvance(text));
    const double line = fm.height();
    const QSizeF size(w + 16, rows.size() * line + 10);
    double bx = x_of(hovered_) + 12;
    if (bx + size.width() > width() - 4)
        bx = x_of(hovered_) - 12 - size.width();
    const QRectF box(std::max(4.0, bx), std::max(2.0, plot.bottom() - size.height() - 8), size.width(),
                     size.height());
    p.setPen(QPen(QColor(ui::colors::BORDER_BRIGHT()), 1));
    p.setBrush(QColor(ui::colors::BG_RAISED()));
    p.drawRoundedRect(box, 4, 4);
    p.setPen(ink);
    for (int i = 0; i < rows.size(); ++i)
        p.drawText(QPointF(box.left() + 8, box.top() + 5 + i * line + fm.ascent()), rows.at(i));
}

void DefiCurveChart::hover_at(const QPointF& pos) {
    int hit = -1;
    const QRectF plot = ladder_rect();
    const int n = static_cast<int>(map_.slippage.quotes.size());
    if (n > 0 && plot.adjusted(0, -6, 0, 6).contains(pos))
        hit = std::clamp(static_cast<int>((pos.x() - plot.left()) / plot.width() * n), 0, n - 1);
    if (hit != hovered_) {
        hovered_ = hit;
        update();
    }
}

void DefiCurveChart::mouseMoveEvent(QMouseEvent* event) {
    hover_at(event->position());
}

void DefiCurveChart::leaveEvent(QEvent*) {
    hovered_ = -1;
    update();
}

} // namespace fincept::screens
