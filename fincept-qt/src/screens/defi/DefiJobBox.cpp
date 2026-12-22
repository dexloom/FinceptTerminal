// src/screens/defi/DefiJobBox.cpp
#include "screens/defi/DefiJobBox.h"

#include <QLocale>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

using namespace fincept::services::defi;

DefiJobBox::DefiJobBox(const DefiContext& context, QWidget* parent) : QWidget(parent) {
    service_ = new DefiService(context.config, this);
    timer_.setSingleShot(true);
    timer_.setInterval(2500);
    connect(&timer_, &QTimer::timeout, this, &DefiJobBox::poll);

    auto* v = new QVBoxLayout(this);
    v->addStretch();
    text_ = defi_label({}, "defiText", this);
    text_->setAlignment(Qt::AlignCenter);
    text_->setWordWrap(true);
    bar_ = new QProgressBar(this);
    bar_->setTextVisible(false); // the line above says how far
    bar_->setMaximumHeight(8);
    bar_->setMinimumWidth(320);
    bar_->setMaximumWidth(420);
    cancel_ = new QPushButton(tr("CANCEL"), this);
    error_ = defi_label({}, "defiError", this);
    error_->setAlignment(Qt::AlignCenter);
    error_->setWordWrap(true);
    v->addWidget(text_);
    v->addWidget(bar_, 0, Qt::AlignHCenter);
    v->addWidget(cancel_, 0, Qt::AlignHCenter);
    v->addWidget(error_);
    v->addStretch();
    connect(cancel_, &QPushButton::clicked, this, &DefiJobBox::cancel);
}

void DefiJobBox::follow(qint64 job_id) {
    stop();
    job_id_ = job_id;
    text_->setText(tr("The server is collecting the data…"));
    error_->clear();
    bar_->setRange(0, 0);
    cancel_->setVisible(may_cancel_);
    cancel_->setEnabled(true);
    if (isVisible())
        poll();
}

void DefiJobBox::stop() {
    job_id_ = 0;
    timer_.stop();
    service_->cancel(DefiService::Slot::Job);
    service_->cancel(DefiService::Slot::JobCancel);
}

void DefiJobBox::poll() {
    if (job_id_ == 0)
        return;
    service_->fetch_job(job_id_, [this](const DefiReply<Job>& r) {
        if (!isVisible())
            return; // an answer that arrived after the page was left: asked again when it is back
        if (!r.ok) {
            stop();
            emit failed(r.error);
            return;
        }
        const Job& job = r.data;
        if (job.state == QLatin1String("done")) {
            stop();
            emit finished();
            return;
        }
        if (job.state == QLatin1String("cancelled")) {
            stop();
            emit cancelled();
            return;
        }
        if (job.state == QLatin1String("error") || job.state == QLatin1String("failed")) {
            stop();
            emit failed(DefiError{false, 0, job.error, {}});
            return;
        }
        if (job.total && *job.total > 0 && job.done) {
            const QLocale english(QLocale::English);
            bar_->setRange(0, 1000);
            bar_->setValue(static_cast<int>(1000 * std::min(1.0, *job.done / *job.total)));
            text_->setText(tr("The server is collecting the data: %1 of %2")
                               .arg(english.toString(*job.done, 'f', 0), english.toString(*job.total, 'f', 0)));
        }
        timer_.start();
    });
}

void DefiJobBox::cancel() {
    if (job_id_ == 0)
        return;
    cancel_->setEnabled(false);
    service_->cancel_job(job_id_, [this](const DefiError* error) {
        if (!error) {
            stop();
            emit cancelled();
        } else if (error->status == 401 || error->status == 403) {
            may_cancel_ = false; // this token may only read
            cancel_->hide();
        } else {
            cancel_->setEnabled(true);
            error_->setText(defi_error_text(*error));
        }
    });
}

void DefiJobBox::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (job_id_ != 0 && !timer_.isActive())
        poll();
}

void DefiJobBox::hideEvent(QHideEvent* event) {
    timer_.stop(); // no polling while nobody is looking
    QWidget::hideEvent(event);
}

} // namespace fincept::screens
