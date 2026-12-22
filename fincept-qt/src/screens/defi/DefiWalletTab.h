// src/screens/defi/DefiWalletTab.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QLineEdit>
#include <QVBoxLayout>
#include <QWidget>

namespace fincept::screens {

/// Any address's Aave and Morpho positions. Nothing is connected or signed: the
/// address is only a question to the server.
class DefiWalletTab : public QWidget {
    Q_OBJECT
  public:
    DefiWalletTab(const DefiContext& context, QWidget* parent = nullptr);

    void reset(int chain);
    void show_wallet(const QString& address);

  private:
    void load(const QString& address);
    void render(const services::defi::Wallet& wallet);
    void add_aave(QVBoxLayout* layout, const services::defi::AaveAccount& account);
    void add_morpho(QVBoxLayout* layout, const services::defi::MorphoAccount& account);

    DefiContext context_;
    services::defi::DefiService* service_ = nullptr;
    QLineEdit* address_ = nullptr;
    QLabel* input_error_ = nullptr;
    QLabel* stamp_ = nullptr;
    DefiStatePane* pane_ = nullptr;
    QVBoxLayout* results_ = nullptr;
};

} // namespace fincept::screens
