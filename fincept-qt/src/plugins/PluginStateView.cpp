#include "plugins/PluginStateView.h"

#include "ui/widgets/EmptyState.h"

#include <QVBoxLayout>

namespace fincept::plugins {

namespace {

ui::LoadingSkeleton::Shape loading_shape(plugin::LoadingShape shape) {
    using From = plugin::LoadingShape;
    using To = ui::LoadingSkeleton::Shape;
    switch (shape) {
        case From::Table:
            return To::Table;
        case From::Chart:
            return To::Chart;
        case From::Cards:
            return To::Cards;
        case From::Text:
            return To::Text;
        case From::Form:
            return To::Form;
        case From::List:
            return To::List;
        case From::Result:
            break;
    }
    return To::Result;
}

class PluginHostStateView final : public QWidget, public plugin::IStateView {
  public:
    explicit PluginHostStateView(QWidget* parent) : QWidget(parent), state_(new ui::EmptyState(this)) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(state_);
        connect(state_, &ui::EmptyState::primary_clicked, this, [this]() { press(true); });
        connect(state_, &ui::EmptyState::secondary_clicked, this, [this]() { press(false); });
    }
    QWidget* widget() override { return this; }
    void show_loading(const QString& title, const QString& message, plugin::LoadingShape shape) override {
        ui::EmptyState::Spec spec;
        spec.glyph = QStringLiteral("…");
        spec.title = title;
        spec.message = message;
        spec.illustration = true;
        spec.illustration_shape = loading_shape(shape);
        state_->apply(spec);
    }
    void show_empty(const QString& title, const QString& message) override {
        state_->apply(ui::EmptyState::no_data_spec(title, message));
    }
    void show_message(const QString& title, const QString& message, const QString& primary, const QString& secondary,
                      const QString& details) override {
        ui::EmptyState::Spec spec = ui::EmptyState::error_spec(message, title, primary, details);
        spec.primary = primary; // error_spec() fills in RETRY for an empty label
        spec.secondary = secondary;
        state_->apply(spec);
    }
    void on_button(std::function<void(bool)> fn) override { handler_ = std::move(fn); }

  private:
    void press(bool primary) {
        const auto handler = handler_; // the handler may replace itself
        if (handler)
            handler(primary);
    }
    ui::EmptyState* state_;
    std::function<void(bool)> handler_;
};

} // namespace

plugin::IStateView* make_plugin_state_view(QWidget* parent) {
    return new PluginHostStateView(parent);
}

} // namespace fincept::plugins
