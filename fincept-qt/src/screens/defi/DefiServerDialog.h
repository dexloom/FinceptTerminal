// src/screens/defi/DefiServerDialog.h
#pragma once
#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>

namespace fincept::screens {

/// The DeFi data server's URL and optional token. The stored token is never read
/// back into the window.
class DefiServerDialog : public QDialog {
    Q_OBJECT
  public:
    explicit DefiServerDialog(QWidget* parent = nullptr);
    void accept() override;

  private:
    QLineEdit* url_ = nullptr;
    QLineEdit* token_ = nullptr;
    QCheckBox* remove_ = nullptr;
    QLabel* error_ = nullptr;
};

} // namespace fincept::screens
