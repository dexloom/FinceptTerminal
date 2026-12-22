// src/screens/defi/DefiLendingTab.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QPushButton>
#include <QTabWidget>
#include <QWidget>

namespace fincept::screens {

class DefiBorrowersPage;
class DefiHistoryPanel;

/// Aave v3 reserves, Morpho markets and vaults, and the borrower rankings. A list is read the first
/// time it is looked at, and again only on REFRESH.
class DefiLendingTab : public QWidget {
    Q_OBJECT
  public:
    enum Page { Reserves, Markets, Vaults, PageCount };

    DefiLendingTab(const DefiContext& context, QWidget* parent = nullptr);

    /// The tab is being looked at: load the current page if it has nothing.
    void activate();
    void reset(int chain);
    /// Offer only the pages of the chain's protocols.
    void set_protocols(const QStringList& protocols);
    /// The rate history under the list, for one reserve (asset) or market (id).
    void show_rates(Page page, const QString& id);
    DefiHistoryPanel* rates_panel(Page page) const { return views_[page].history; }
    void show_page(Page page); ///< PageCount = the Borrowers page
    DefiBorrowersPage* borrowers_page() const { return borrowers_; }

  private:
    struct View {
        QTableWidget* table = nullptr;
        DefiStatePane* pane = nullptr;
        QLabel* stamp = nullptr;
        QLabel* count = nullptr;
        QPushButton* more = nullptr;
        bool requested = false; ///< loading or loaded
        QWidget* rates = nullptr; ///< reserves and markets: the clicked row's history
        QLabel* rates_title = nullptr;
        DefiHistoryPanel* history = nullptr;
    };

    QWidget* build_page(Page page, const QString& note, const QStringList& headers);
    void load(Page page, bool append);
    void render(Page page);
    void set_counts(Page page, int total);
    void failed(Page page, const services::defi::DefiError& error, bool append);

    DefiContext context_;
    services::defi::DefiService* service_ = nullptr;
    QTabWidget* pages_ = nullptr;
    DefiBorrowersPage* borrowers_ = nullptr;
    View views_[PageCount];
    QVector<services::defi::AaveReserve> reserves_;
    QVector<services::defi::MorphoMarket> markets_;
    QVector<services::defi::MorphoVault> vaults_;
};

} // namespace fincept::screens
