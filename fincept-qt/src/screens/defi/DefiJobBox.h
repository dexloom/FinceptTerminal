// src/screens/defi/DefiJobBox.h
#pragma once
#include "screens/defi/DefiWidgets.h"

#include <QHideEvent>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
#include <QWidget>

namespace fincept::screens {

/// Follows a server job (a 202 answer): progress and CANCEL. It is asked about only while this
/// widget is visible; a token that may not cancel (401 / 403) loses the button.
class DefiJobBox : public QWidget {
    Q_OBJECT
  public:
    DefiJobBox(const DefiContext& context, QWidget* parent = nullptr);

    void follow(qint64 job_id);
    /// Stop following; the job itself goes on.
    void stop();
    /// Another server or token: offer CANCEL again.
    void forget_refusal() { may_cancel_ = true; }

  signals:
    void finished(); ///< done: ask for the result again
    void cancelled();
    void failed(const fincept::services::defi::DefiError& error);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    void poll();
    void cancel();

    services::defi::DefiService* service_ = nullptr;
    QLabel* text_ = nullptr;
    QLabel* error_ = nullptr;
    QProgressBar* bar_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QTimer timer_;
    qint64 job_id_ = 0; ///< 0 = none
    bool may_cancel_ = true;
};

} // namespace fincept::screens
