// ppc750.hpp - the powerpc 750 processor core, Apple's G3
// references: MPC750 RISC Microprocessor Family User's Manual, rev. 1 (MPC750UM/D, "750UM")

#pragma once

#include "happymac/cpu/ppc/ppc604.hpp"

namespace happymac {

// the 603e's bus and cache states, page tables searched by hardware, 32 KB eight-way caches,
// two instructions a clock and a second-level cache of its own
struct Ppc750Model {
    static constexpr bool k604 = false, k604e = false, k603e = true, k603ev = false, k750 = true;
    // version $0008 (750UM 2.1.1), revision 2.1: the device trees of a power macintosh g3 and a powerbook g3
    static constexpr uint32_t kPvr = 0x00080201u;
    static constexpr uint32_t kXerImplemented = 0xE000007Fu;
    static constexpr unsigned kEstimate = 6;  // eighths of a clock a word, with the estimated timing
    static constexpr unsigned kTlbSets = 64, kTlbSetBits = 6;  // 750UM 5.4.3.1
    static constexpr unsigned kWays = 8, kSets = 128;          // 750UM 3.2, 3.3
    static constexpr unsigned kCounters = 4;
    // units: two integer, load/store, floating point, system; a station each, two for loads
    static constexpr unsigned kUnits = 5, kStations = 2, kCompletion = 6, kRenames = 6, kQueue = 6;
    static constexpr unsigned kTracked = 72, kPipeWords = 6 + 5 + 4 + 2 + 6 + 6 + 6 + 6 + 72, kCourses = 6;
    template <unsigned N> using Ring = Ppc604Model::Ring<N>;
    struct Timing {
        uint64_t clock = 0;    // the last retirement
        uint64_t fetched = 0;  // the cycle the next instruction enters the queue
        uint64_t dispatched = 0, retired = 0;
        uint8_t inFetch = 0, inDispatch = 0, inRetire = 0;
        std::array<uint64_t, kUnits> unit{};
        std::array<Ring<1>, 4> single{};  // the others' one station
        Ring<2> loads{};
        Ring<kQueue> queue{};
        Ring<kCompletion> completion{};
        Ring<kRenames> gprs{}, fprs{};
        std::array<uint64_t, kTracked> ready{};
        uint64_t stationFree(unsigned unit) const { return unit == 2 ? loads.free() : single[unit > 2 ? unit - 1 : unit].free(); }
        void takeStation(unsigned unit, uint64_t until) {
            if (unit == 2) loads.take(until);
            else single[unit > 2 ? unit - 1 : unit].take(until);
        }
    };
    // the history of 512, and the 64 branches whose targets are held
    using Predictor = Ppc604Model::Predictor;
};
using Ppc750 = Ppc60x<Ppc750Model>;
extern template class Ppc60x<Ppc750Model>;

}  // namespace happymac
