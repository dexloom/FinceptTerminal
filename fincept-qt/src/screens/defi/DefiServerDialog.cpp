// src/screens/defi/DefiServerDialog.cpp
#include "screens/defi/DefiServerDialog.h"

#include "services/defi/DefiSettings.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QUrl>
#include <QVBoxLayout>

namespace fincept::screens {

using namespace fincept::services::defi;

DefiServerDialog::DefiServerDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("DeFi data server"));
    setMinimumWidth(460);
    auto* v = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    url_ = new QLineEdit(stored_server_url(), this);
    url_->setPlaceholderText(default_server_url());
    token_ = new QLineEdit(this);
    token_->setEchoMode(QLineEdit::Password);
    const bool stored = has_stored_token();
    token_->setPlaceholderText(stored ? tr("Stored — leave empty to keep it") : tr("Only if the server asks for one"));
    remove_ = new QCheckBox(tr("Remove the stored token"), this);
    remove_->setVisible(stored);
    form->addRow(tr("Server URL"), url_);
    form->addRow(tr("Token"), token_);
    form->addRow(QString(), remove_);
    v->addLayout(form);

    auto* note = new QLabel(tr("The server receives the addresses you look up. Your Fincept API key and session are "
                               "never sent to it. Over plain http, use a server on this computer or a network "
                               "you trust."),
                            this);
    note->setWordWrap(true);
    v->addWidget(note);
    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("defiError"));
    error_->setTextFormat(Qt::PlainText);
    error_->setWordWrap(true);
    error_->hide();
    v->addWidget(error_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &DefiServerDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(buttons);
}

void DefiServerDialog::accept() {
    const QString text = url_->text().trimmed().isEmpty() ? default_server_url() : url_->text().trimmed();
    const QUrl url(text, QUrl::StrictMode);
    QString problem;
    if (!url.isValid() || url.host().isEmpty() ||
        (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https")))
        problem = tr("The URL must start with http:// or https:// and name a host.");
    else if (!url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment())
        problem = tr("Put the token in the Token field: the URL may hold no user, query or fragment.");
    else
        problem = save_server_config(text, token_->text().trimmed(), remove_->isChecked());
    if (!problem.isEmpty()) {
        error_->setText(problem);
        error_->show();
        return;
    }
    QDialog::accept();
}

} // namespace fincept::screens
