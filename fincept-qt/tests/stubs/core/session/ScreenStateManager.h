#pragma once
// TEST STUB — shadows src/core/session/ScreenStateManager.h for widget test targets (tests/CMakeLists.txt
// puts tests/stubs first on their include path). The real one writes screen state to cache.db.

namespace fincept::screens {
class IStatefulScreen;
}

namespace fincept {

class ScreenStateManager {
  public:
    static ScreenStateManager& instance() {
        static ScreenStateManager s;
        return s;
    }
    void notify_changed(screens::IStatefulScreen*) {}
};

} // namespace fincept
