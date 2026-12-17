#pragma once
#include <string>

namespace virtual_display {
struct Result {
    bool ok;
    bool active;
    std::wstring detail;
};
Result Query();
Result Enable();
Result Disable();
bool RecoverIfLost();
bool ProbeGuard();
}
