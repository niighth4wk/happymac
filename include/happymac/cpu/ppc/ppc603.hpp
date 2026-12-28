// ppc603.hpp - the powerpc 603, 603e and 603ev processor cores
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD rev. 1, "603UM"),
// with appendix C, the PowerPC 603 supplement

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

namespace happymac {

// two mmus searched by software, 8 KB two-way caches, two instructions a clock
struct Ppc603Model {
    static constexpr bool k604 = false, k604e = false, k603e = false, k603ev = false, k750 = false;
    // version $0003, revision 1 (603UM C.2, table 4-8)
    static constexpr uint32_t kPvr = 0x00030001u;
    static constexpr uint32_t kXerImplemented = 0xE000007Fu;
    static constexpr unsigned kEstimate = 14;  // eighths of a clock a word, with the estimated timing
    static constexpr unsigned kTlbSets = 32, kTlbSetBits = 5;  // 603UM 5.4.3
    static constexpr unsigned kWays = 2, kSets = 128, kCounters = 2;
    static constexpr unsigned kTracked = 72, kPipeWords = 96, kCourses = 4;
    struct Timing {
        uint64_t clock = 0;     // the last retirement
        uint64_t fetched = 0;   // the cycle the next instruction enters the queue
        uint64_t dispatched = 0, retired = 0;
        uint8_t inFetch = 0, inDispatch = 0, inRetire = 0, next = 0;
        std::array<uint64_t, 5> unit{}, station{};
        std::array<uint64_t, 5> completion{};  // the five entries' retirements
        std::array<uint64_t, kTracked> ready{};
    };
    struct Predictor {  // guesses from the instruction alone
        bool same(const Predictor&) const { return true; }
    };
};

using Ppc603 = Ppc60x<Ppc603Model>;
using Ppc603Vector = Ppc60xVector;
namespace msr603 = msr60x;

extern template class Ppc60x<Ppc603Model>;

// the 603 with 16 KB four-way caches, a store a clock, a second adder and no direct-store bus
struct Ppc603eModel : Ppc603Model {
    static constexpr bool k603e = true;
    // version $0006, the PID6 part; revisions count from $0100 (603UM 1.3.1.1)
    static constexpr uint32_t kPvr = 0x00060103u;
    static constexpr unsigned kWays = 4;
};
using Ppc603e = Ppc60x<Ppc603eModel>;
extern template class Ppc60x<Ppc603eModel>;

// the 603e's PID7v part, the 603ev: a faster divide, cache broadcasts and clocks from 4.5 to 6 times the bus
struct Ppc603evModel : Ppc603eModel {
    static constexpr bool k603ev = true;
    // version $0007; from level $0200 hid0 has the bits modelled here (603UM 1.3.1.2)
    static constexpr uint32_t kPvr = 0x00070200u;
};
using Ppc603ev = Ppc60x<Ppc603evModel>;
extern template class Ppc60x<Ppc603evModel>;

}  // namespace happymac
