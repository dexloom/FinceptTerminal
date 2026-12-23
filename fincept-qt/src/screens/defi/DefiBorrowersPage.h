// src/screens/defi/DefiBorrowersPage.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHideEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTimer>
#include <QWidget>

namespace fincept::screens {

class DefiJobBox;

/// Debtors ranked by health factor or debt. Nothing is asked until LOAD: the
/// server may have to build the ranking as a job, which is then followed (only
/// while this page is visible) until it finishes or is cancelled. A row opens the
/// address in the Wallet tab. With LIVE ticked the server's live view is asked for again and again,
/// one request at a time and only while this page is on screen.
class DefiBorrowersPage : public QWidget {
    Q_OBJECT
  public:
    DefiBorrowersPage(const DefiContext& context, QWidget* parent = nullptr);

    void reset(int chain);
    void set_markets(const QVector<services::defi::MorphoMarket>& markets);
    /// "aave-v3", "aave-v4" or "morpho".
    void set_protocol(const QString& protocol);
    /// Morpho is chosen and no market list has been given since the last reset.
    bool wants_markets() const;
    /// The chain's protocols: only those are offered.
    void set_protocols(const QStringList& protocols);
    /// Reads the ranking. Without `build_agreed` it first asks the server what it has indexed, and
    /// asks the user before anything that would scan the chain's history.
    void load(bool build_agreed = false);
    /// How often the live view is asked for (tests shorten it).
    void set_live_interval(int ms) { live_interval_ms_ = ms; }
    bool refresh_scheduled() const { return refresh_timer_.isActive(); }

  signals:
    void markets_wanted(); ///< the market picker needs the Morpho list

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    QString market_id() const;
    void update_controls();
    void render(const services::defi::Borrowers& list);
    void fetch_spokes();
    void add_spoke(const QString& address, const QString& name);
    /// Sends query_.
    void request();
    bool on_screen() const;
    void schedule_refresh();
    /// No more refreshes, and LIVE unticked. The rows stay.
    void end_live();
    void live_unticked();
    void live_failed(const services::defi::DefiError& error);
    void show_audit(const services::defi::LiveInfo& live);

    DefiContext context_;
    services::defi::DefiService* service_ = nullptr;
    QComboBox* protocol_ = nullptr;
    QComboBox* market_ = nullptr;
    QComboBox* spoke_ = nullptr; ///< Aave v4
    QComboBox* sort_ = nullptr;
    QLineEdit* max_hf_ = nullptr;
    QLabel* input_error_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* stamp_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    DefiStatePane* pane_ = nullptr;
    QTableWidget* table_ = nullptr;
    DefiJobBox* job_ = nullptr;
    QLineEdit* min_debt_ = nullptr;
    QCheckBox* hide_bad_ = nullptr;
    bool max_hf_typed_ = false; ///< the health factor limit is the user's own
    QCheckBox* show_abandoned_ = nullptr; ///< Morpho
    QLabel* min_debt_label_ = nullptr;
    QString asked_min_debt_usd_; ///< to notice a server that ignores it
    QHash<QString, QString> market_names_;
    QHash<QString, QString> loan_symbols_;

    QCheckBox* live_ = nullptr;
    QLabel* live_note_ = nullptr; ///< the audit, when all agrees
    QLabel* live_warning_ = nullptr;
    QTimer refresh_timer_;
    QElapsedTimer sent_;          ///< since the last request
    QDeadlineTimer refresh_due_;  ///< when the next one is
    int live_interval_ms_ = 12000;
    services::defi::DefiService::BorrowerQuery query_; ///< what was last asked for
    services::defi::Envelope shown_;                   ///< of the rows in the table
    bool in_flight_ = false;                           ///< a ranking was asked for and is not here yet
    bool following_ = false;                           ///< a live ranking is shown and is to be refreshed
};

} // namespace fincept::screens
