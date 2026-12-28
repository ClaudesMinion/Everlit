// Game pads, read straight from evdev: any number, plugged in or out at any time, Steam's virtual one included. A thread of its own
// waits for them, so no frame ever does. All pads are one: a button is down while it is down on any of them, so that Steam's virtual
// pad beside the real one it copies does not press twice. Codes are evdev's and go by position: BTN_SOUTH is A on an Xbox pad.
#pragma once
#include <linux/input-event-codes.h>
#include <utility>
#include <vector>

namespace amdnr {
constexpr int kPadOpen = 0x7001;   // the open gesture was held long enough

class Pads {
public:
    // What happened since the last call: buttons (the D-pad's and the left stick's directions as BTN_DPAD_*), and kPadOpen once both of
    // Select and Start, or with select_alone Select and nothing else, are held for half a second.
    void take(std::vector<std::pair<int, bool>>& out, bool select_alone);
};
Pads& pads();
}  // namespace amdnr
