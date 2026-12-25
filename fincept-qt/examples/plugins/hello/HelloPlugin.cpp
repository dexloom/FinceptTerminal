// A sample Fincept Terminal plugin: one screen that follows the theme, keeps a
// setting and its own UI state, and makes one HTTP request. Uses only Qt and the
// plugin API headers.

#include "PluginApi.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace api = fincept::plugin;

class HelloScreen : public QWidget, public api::IPluginScreen {
    Q_OBJECT
    Q_INTERFACES(fincept::plugin::IPluginScreen)
  public:
    HelloScreen(api::IHostServices& host, QWidget* parent) : QWidget(parent), host_(host) {
        auto* layout = new QVBoxLayout(this);
        greeting_ = new QLabel(this);
        greeting_->setTextFormat(Qt::PlainText);
        layout->addWidget(greeting_);

        auto* name_row = new QHBoxLayout;
        name_ = new QLineEdit(host_.settings().value("name"), this);
        name_->setObjectName("helloName");
        name_->setPlaceholderText(tr("Your name"));
        auto* save = new QPushButton(tr("Save name"), this);
        save->setObjectName("helloSave");
        name_row->addWidget(name_);
        name_row->addWidget(save);
        layout->addLayout(name_row);

        auto* url_row = new QHBoxLayout;
        url_ = new QLineEdit(this);
        url_->setObjectName("helloUrl");
        url_->setPlaceholderText(tr("https://…"));
        auto* get = new QPushButton(tr("GET"), this);
        get->setObjectName("helloGet");
        url_row->addWidget(url_);
        url_row->addWidget(get);
        layout->addLayout(url_row);

        answer_ = new QLabel(this);
        answer_->setObjectName("helloAnswer");
        answer_->setTextFormat(Qt::PlainText);
        answer_->setWordWrap(true);
        layout->addWidget(answer_);
        layout->addStretch();

        connect(save, &QPushButton::clicked, this, [this]() {
            QString error;
            if (!host_.settings().write("name", name_->text(), &error))
                host_.log().write(api::LogLevel::Warn, "Could not save the name: " + error);
            greet();
        });
        connect(get, &QPushButton::clicked, this, [this]() { fetch(); });
        connect(url_, &QLineEdit::textEdited, this, [this]() { host_.screen_state().changed(this); });
        host_.theme().on_changed(this, [this]() { restyle(); });
        greet();
        restyle();
    }

    void restore_state(const QVariantMap& state) override { url_->setText(state.value("url").toString()); }
    QVariantMap save_state() const override { return {{"url", url_->text()}}; }

  private:
    void greet() {
        const QString name = host_.settings().value("name");
        greeting_->setText(name.isEmpty() ? tr("Hello.") : tr("Hello, %1.").arg(name));
    }

    void restyle() {
        api::ITheme& theme = host_.theme();
        setStyleSheet(QString("QLabel{color:%1;} QLineEdit{background:%2;color:%1;border:1px solid %3;padding:4px;}")
                          .arg(theme.color("text_primary").name(), theme.color("bg_raised").name(),
                               theme.color("border_med").name()));
        greeting_->setFont(theme.font(4));
    }

    void fetch() {
        answer_->setText(tr("Asking…"));
        host_.http().get(QUrl(url_->text()), {{"Accept", "text/plain"}}, this, [this](const api::HttpReply& reply) {
            answer_->setText(reply.ok() ? QString::fromUtf8(reply.body.left(500))
                                        : tr("Failed (%1): %2").arg(reply.status).arg(reply.error));
        });
    }

    api::IHostServices& host_;
    QLabel* greeting_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* url_ = nullptr;
    QLabel* answer_ = nullptr;
};

class HelloPlugin : public QObject, public api::IFinceptPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FINCEPT_PLUGIN_IID FILE "hello.json")
    Q_INTERFACES(fincept::plugin::IFinceptPlugin)
  public:
    bool initialize(api::IHostServices* host, QString*) override {
        host_ = host;
        return true;
    }
    QWidget* create_screen(const QString& screen_id, QWidget* parent) override {
        return screen_id == "hello" ? new HelloScreen(*host_, parent) : nullptr;
    }

  private:
    api::IHostServices* host_ = nullptr;
};

#include "HelloPlugin.moc"
