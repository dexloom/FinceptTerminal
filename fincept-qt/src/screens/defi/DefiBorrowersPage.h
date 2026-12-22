// src/screens/defi/DefiBorrowersPage.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QWidget>

namespace fincept::screens {

class DefiJobBox;

/// Debtors ranked by health factor or debt. Nothing is asked until LOAD: the
/// server may have to build the ranking as a job, which is then followed (only
/// while this page is visible) until it finishes or is cancelled. A row opens the
/// address in the Wallet tab.
class DefiBorrowersPage : public QWidget {
    Q_OBJECT
  public:
    DefiBorrowersPage(const DefiContext& context, QWidget* parent = nullptr);

    void reset(int chain);
    void set_markets(const QVector<services::defi::MorphoMarket>& markets);
    /// "aave-v3" or "morpho".
    void set_protocol(const QString& protocol);
    /// Morpho is chosen and no market list has been given since the last reset.
    bool wants_markets() const;
    /// The chain's protocols: only those are offered.
    void set_protocols(const QStringList& protocols);
    /// Reads the ranking. Without `build_agreed` it first asks the server what it has indexed, and
    /// asks the user before anything that would scan the chain's history.
    void load(bool build_agreed = false);

  signals:
    void markets_wanted(); ///< the market picker needs the Morpho list

  private:
    QString market_id() const;
    void update_controls();
    void render(const services::defi::Borrowers& list);

    DefiContext context_;
    services::defi::DefiService* service_ = nullptr;
    QComboBox* protocol_ = nullptr;
    QComboBox* market_ = nullptr;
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
};

} // namespace fincept::screens
