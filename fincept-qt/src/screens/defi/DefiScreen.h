// src/screens/defi/DefiScreen.h
#pragma once
#include "screens/common/IStatefulScreen.h"
#include "screens/defi/DefiWidgets.h"

#include <QHash>
#include <QComboBox>
#include <QPushButton>
#include <QTabWidget>
#include <QWidget>

namespace fincept::screens {

class DefiPoolsTab;
class DefiLendingTab;
class DefiWalletTab;

/// DeFi: Uniswap and Curve pools and their liquidity, Aave / Morpho lending, any
/// wallet's positions — read from a DeFi data server. Strictly read-only. Nothing
/// is requested until the screen is shown, and nothing is polled unless the user ticks Live on the
/// Borrowers page.
class DefiScreen : public QWidget, public IStatefulScreen {
    Q_OBJECT
  public:
    /// The app's screen: server URL and token from the settings.
    explicit DefiScreen(QWidget* parent = nullptr);
    /// A given server configuration (tests).
    DefiScreen(services::defi::DefiService::ConfigProvider config, QWidget* parent);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "defi"; }
    int state_version() const override { return 1; }

    DefiPoolsTab* pools_tab() const { return pools_; }
    DefiLendingTab* lending_tab() const { return lending_; }
    DefiWalletTab* wallet_tab() const { return wallet_; }
    void show_tab(int index);

  protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void build_ui();
    DefiContext context();
    void load_chains();
    void on_chain_changed();
    void activate_current();
    void reset_tabs();
    void apply_protocols();
    void edit_server();

    services::defi::DefiService::ConfigProvider config_;
    services::defi::DefiService* service_ = nullptr;
    QWidget* content_ = nullptr;
    QComboBox* chain_ = nullptr;
    QLabel* chain_status_ = nullptr;
    QLabel* server_url_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    DefiPoolsTab* pools_ = nullptr;
    DefiLendingTab* lending_ = nullptr;
    DefiWalletTab* wallet_ = nullptr;
    QHash<int, QStringList> protocols_; ///< by chain, from /chains
    bool chains_requested_ = false;
    bool server_editable_ = false; ///< the configuration is the stored one
};

} // namespace fincept::screens
