#pragma once
// PluginsSection — Settings > Plugins: the plugin files found, and the user's
// approval of each. The whole section is closed to agents (MCP UI automation and
// AI tools): enabling a plugin runs its code with all of the terminal's rights.

#include "plugins/PluginManager.h"

#include <QWidget>

class QLabel;
class QVBoxLayout;

namespace fincept::screens {

class PluginsSection : public QWidget {
    Q_OBJECT
  public:
    explicit PluginsSection(QWidget* parent = nullptr);

  protected:
    void showEvent(QShowEvent* event) override;

  private:
    void reload();
    void toggle(const plugins::PluginEntry& entry, bool enable);

    QVBoxLayout* list_ = nullptr;
    QLabel* notice_ = nullptr;
};

} // namespace fincept::screens
