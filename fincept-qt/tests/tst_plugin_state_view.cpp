// tst_plugin_state_view — the IStateView a plugin is given: loading with its sentence and shape,
// the empty and message states, and which button was pressed.
#include "plugins/PluginStateView.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/LoadingSkeleton.h"

#include <QLabel>
#include <QPushButton>
#include <QtTest>

#include <memory>

using fincept::plugin::IStateView;
using fincept::plugin::LoadingShape;

namespace {

bool says(const QWidget* root, const QString& text) {
    for (const QLabel* label : root->findChildren<QLabel*>())
        if (label->isVisible() && label->text().contains(text))
            return true;
    return false;
}

QPushButton* button(const QWidget* root, const QString& text) {
    for (QPushButton* b : root->findChildren<QPushButton*>())
        if (b->isVisible() && b->text().contains(text))
            return b;
    return nullptr;
}

} // namespace

class TstPluginStateView : public QObject {
    Q_OBJECT
  private slots:
    void loading_shows_title_sentence_and_shape() {
        std::unique_ptr<QWidget> parent(new QWidget);
        IStateView* view = fincept::plugins::make_plugin_state_view(parent.get());
        QCOMPARE(view->widget()->parentWidget(), parent.get());
        parent->resize(700, 600);
        view->widget()->resize(700, 600);
        parent->show();
        view->show_loading("Reading", "This can take a while.", LoadingShape::Table);
        QTRY_VERIFY(says(view->widget(), "This can take a while."));
        QVERIFY(says(view->widget(), "Reading"));
        auto* skeleton = view->widget()->findChild<fincept::ui::LoadingSkeleton*>();
        QVERIFY(skeleton);
        QCOMPARE(skeleton->shape(), fincept::ui::LoadingSkeleton::Shape::Table);
        view->show_loading("Again");
        QTRY_VERIFY(!says(view->widget(), "This can take a while."));
    }

    void message_buttons_say_which_was_pressed() {
        std::unique_ptr<QWidget> parent(new QWidget);
        IStateView* view = fincept::plugins::make_plugin_state_view(parent.get());
        view->widget()->resize(700, 600);
        parent->resize(700, 600);
        parent->show();
        QList<bool> pressed;
        view->on_button([&pressed](bool primary) { pressed << primary; });
        view->show_message("Failed", "No answer.", "AGAIN", "SETTINGS");
        QTRY_VERIFY(button(view->widget(), "AGAIN"));
        button(view->widget(), "AGAIN")->click();
        button(view->widget(), "SETTINGS")->click();
        QCOMPARE(pressed, (QList<bool>{true, false}));
        view->show_empty("Nothing", "No rows.");
        QTRY_VERIFY(says(view->widget(), "No rows."));
        QVERIFY(!button(view->widget(), "AGAIN"));
    }
};

QTEST_MAIN(TstPluginStateView)
#include "tst_plugin_state_view.moc"
