// src/screens/defi/DefiHistoryPanel.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QButtonGroup>
#include <QLabel>
#include <QShowEvent>
#include <QStackedWidget>
#include <QWidget>

namespace fincept::screens {

class DefiJobBox;
class DefiSeriesChart;

/// The last 24 h, 7 d or 30 d of a pool (price, and volume below it) or of a lending market
/// (supply and borrow APY). Asked for only while it is shown; a long window the server has not
/// collected yet runs as a job, with progress and CANCEL.
class DefiHistoryPanel : public QWidget {
    Q_OBJECT
  public:
    enum Kind { Pool, Rates };

    DefiHistoryPanel(const DefiContext& context, Kind kind, QWidget* parent = nullptr);

    /// What to show; `subject` is the route below the chain ("pools/0x…",
    /// "lending/morpho/markets/0x…"). Empty drops what is shown and in flight.
    void set_subject(int chain, const QString& subject);
    /// Shown instead of a history the server does not offer.
    void set_unavailable(const QString& title, const QString& why);
    void set_inverted(bool inverted);
    void set_window(int hours);

    DefiSeriesChart* main_chart() const { return main_; }
    DefiSeriesChart* volume_chart() const { return volume_; }

  protected:
    void showEvent(QShowEvent* event) override;

  private:
    void load(bool same_window = false);
    void render();

    DefiContext context_;
    Kind kind_;
    services::defi::DefiService* service_ = nullptr;
    QButtonGroup* windows_ = nullptr;
    QLabel* stamp_ = nullptr;
    QLabel* note_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    DefiStatePane* pane_ = nullptr;
    DefiJobBox* job_ = nullptr;
    DefiSeriesChart* main_ = nullptr;
    DefiSeriesChart* volume_ = nullptr; ///< pools only
    services::defi::History history_;
    QString subject_;
    int hours_ = 24;
    qint64 from_ = 0;
    qint64 to_ = 0;
    bool inverted_ = false;
    bool wanted_ = false; ///< the subject has not been asked for yet
};

} // namespace fincept::screens
