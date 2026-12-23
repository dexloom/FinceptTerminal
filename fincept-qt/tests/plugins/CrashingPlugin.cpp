// Test plugin for tst_plugin_host: dies, or refuses, as the environment says.
#include "PluginApi.h"

#include <cstdlib>

class CrashingPlugin : public QObject, public fincept::plugin::IFinceptPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FINCEPT_PLUGIN_IID FILE "crashing.json")
    Q_INTERFACES(fincept::plugin::IFinceptPlugin)
  public:
    bool initialize(fincept::plugin::IHostServices*, QString*) override {
        if (qEnvironmentVariableIsSet("TST_PLUGIN_CRASH"))
            std::_Exit(3); // like a crash: nothing unwinds, the loading marker stays
        return true;
    }
    QWidget* create_screen(const QString&, QWidget*) override { return nullptr; }
};

#include "CrashingPlugin.moc"
