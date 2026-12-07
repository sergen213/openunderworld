// AMD Anti-Lag marker sequencing (docs/RENDERING.md "Anti-Lag"), kept free of Vulkan so it can be unit tested.
//
// This is the game-integrated "Anti-Lag 2" API (VK_AMD_anti_lag: INPUT before input is sampled, PRESENT when the frame's
// work is submitted). Drivers count frames by vkQueuePresentKHR, not by our markers: Mesa's RADV (26.3, vk_frame_pacer)
// opens a frame per present, evaluates finished ones at each INPUT and, when its 8-slot ring is full, silently stops
// timing; Mesa's older VK_LAYER_MESA_anti_lag (26.2) took a ring slot per present, freed only by INPUT, and crashed when
// presents outran INPUTs. So the rule is: every present is covered by a recent INPUT, at most a small fixed number of
// presents per INPUT:
// - present loops nested inside one main-loop iteration (cinematics, the loading screen) never call beginInput(); a
//   present without one gets an INPUT of its own right before it;
// - FSR frame generation presents twice per frame (generated + real image) behind a single INPUT/PRESENT pair: two
//   presents per INPUT is within the ring on every driver, and the driver only sees the frame's CPU work once.
#pragma once

#include <cstdint>
#include <utility>

namespace ou::render {

class AntiLagMarkers {
public:
    enum class Call { Off, Input, Present }; // vkAntiLagUpdateAMD: mode OFF / ON + stage INPUT / ON + stage PRESENT

    // Main loop, before input is read. `wanted` = the setting.
    template <class Emit>
    void beginInput(bool wanted, Emit&& emit) {
        if (!wanted) {
            off(emit);
            return;
        }
        emit(Call::Input, ++frameIndex_);
        on_ = marked_ = true;
    }

    // Right before the frame's image(s) (one, or generated + real with frame generation) are presented or queued for
    // the present thread.
    template <class Emit>
    void beforePresent(Emit&& emit) {
        if (!on_) return;
        if (!std::exchange(marked_, false)) emit(Call::Input, ++frameIndex_);
        emit(Call::Present, frameIndex_);
    }

    bool on() const { return on_; }
    void reset() { on_ = marked_ = false; } // new device: the driver starts OFF

private:
    template <class Emit>
    void off(Emit& emit) {
        marked_ = false;
        if (std::exchange(on_, false)) emit(Call::Off, frameIndex_);
    }

    bool on_ = false;     // ON sent since the last OFF
    bool marked_ = false; // INPUT sent, its present still due
    uint64_t frameIndex_ = 0;
};

} // namespace ou::render
