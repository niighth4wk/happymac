// pc_card_ejectors.hpp - a powerbook's two pc card ejectors and the switches the cards hold
// references: PowerBook 2400c Developer Note ch. 1; the power managers' programs in the ROMs
//             83C54F75 and 276EC1F1, which heat a wire until the switch opens

#pragma once

#include <array>
#include <functional>
#include <utility>

#include "happymac/core/scheduler.hpp"
#include "happymac/core/types.hpp"

namespace happymac {

class PcCardEjectors {
public:
    static constexpr unsigned kSockets = 2;
    // no source gives the wire's time: chosen
    static constexpr double kSeconds = 0.5;

    PcCardEjectors(Scheduler& scheduler, const MasterClock& clock) : scheduler_(scheduler), clock_(clock) {}

    void setCardIn(unsigned socket, bool in) { cardIn_[socket] = in; }
    bool cardIn(unsigned socket) const { return cardIn_[socket]; }
    void onEjected(std::function<void(unsigned)> f) { ejected_ = std::move(f); }
    // the wire's gate; let go early, it cools and the card stays
    void heat(unsigned socket, bool on) {
        auto& pull = pulls_[socket];
        if (on == (pull != 0)) return;
        if (!on) {
            scheduler_.cancel(pull);
            pull = 0;
            return;
        }
        pull = scheduler_.scheduleAfter(Tick(kSeconds * double(clock_.masterRate())), [this, socket] {
            pulls_[socket] = 0;
            if (cardIn_[socket] && ejected_) ejected_(socket);
        }, "PC card ejector");
    }

private:
    Scheduler& scheduler_;
    const MasterClock& clock_;
    std::array<bool, kSockets> cardIn_{};
    std::array<Scheduler::Handle, kSockets> pulls_{};
    std::function<void(unsigned)> ejected_;
};

}  // namespace happymac
