// Which of 1/2, 1/3 and 1/4 per frame may run now. The network's light is older with each, and the lower the frame rate the farther
// the picture has moved since: 1/3 and 1/4 need the game's own motion to be carried well, and a frame rate each (docs/GATES.md).
#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace amdnr {
inline constexpr int kShareFps[5] = {0, 0, 0, 60, 120};   // by the frames a run is spread over

class ShareGate {
public:
    // Once a frame of the game's: seconds since the last one; the game's motion is in use. Generated frames don't count
    void step(float dt, bool motion) {
        motion_ = motion;
        if (dt > 0 && dt < 1) times_.push_back(dt); else if (dt >= 1) { times_.clear(); span_ = 0; return; }   // paused, or loading: says nothing
        if ((span_ += dt) < 1) return;
        // of each second the middle frame's time: a stutter is one frame, however long
        std::nth_element(times_.begin(), times_.begin() + long(times_.size() / 2), times_.end()); fps_ = 1 / times_[times_.size() / 2]; times_.clear(); span_ = 0;
        for (int q = 3; q <= 4; ++q) {   // on at its limit for 3 seconds (a game held to just that has it), off 10 % below it for 8
            int& n = held_[q]; const float limit = float(kShareFps[q]);
            const bool against = open_[q] ? fps_ < 0.9f * limit : fps_ >= 0.98f * limit;
            n = against ? n + 1 : std::max(0, n - 1);
            if (n >= (open_[q] ? 8 : 3)) { open_[q] = !open_[q]; n = 0; }
        }
    }
    bool may(int q) const { return q < 3 || (motion_ && open_[q]); }
    int use(int wanted) const { while (!may(wanted)) --wanted; return wanted; }
    // The menu's line on what is greyed, "" when nothing is
    std::string why() const {
        if (!motion_) return "1/3 and 1/4 need the game's motion data.";
        std::string t; for (int q = 3; q <= 4; ++q) if (!may(q)) t += (t.empty() ? "1/" : ", 1/") + std::to_string(q) + " needs " + std::to_string(kShareFps[q]) + " fps";
        return t.empty() ? t : t + ".";
    }
private:
    std::vector<float> times_; float span_ = 0, fps_ = 0; bool motion_ = false, open_[5] = {}; int held_[5] = {};
};
}  // namespace amdnr
