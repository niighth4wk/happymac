// ppc604.hpp - the powerpc 604 and 604e processor cores
// references: PowerPC 604 RISC Microprocessor User's Manual (MPC604UM/AD, "604UM"); PowerPC 604e RISC
// Microprocessor User's Manual (MPC604EUM/AD, "604eUM"), 1.2 and appendix C

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

namespace happymac {

// two mmus that search the page table themselves, 16 KB four-way caches, four instructions a clock
struct Ppc604Model {
    static constexpr bool k604 = true, k604e = false, k603e = false, k603ev = false, k750 = false;
    // version $0004; revisions count from 0 (604UM 2.1.1)
    static constexpr uint32_t kPvr = 0x00040000u;
    // bits 16-23, reserved in the architecture, are held, as recorded on a 604
    static constexpr uint32_t kXerImplemented = 0xE000FF7Fu;
    static constexpr unsigned kEstimate = 6;  // eighths of a clock a word, with the estimated timing
    static constexpr unsigned kTlbSets = 64, kTlbSetBits = 6;  // 604UM 5.4.3.1
    static constexpr unsigned kWays = 4, kSets = 128;          // 604UM 3.1, 3.2
    static constexpr unsigned kCounters = 2;                   // of the performance monitor
    // the scoreboard adds the eight cr fields; a branch's key is who corrected the fetcher, and which way it went
    static constexpr unsigned kTracked = 80, kPipeWords = 168, kCourses = 8;

    // reservation stations: two single-cycle integer units, then load/store, floating point,
    // multiple-cycle integer and branch, two entries each (604UM 6.4.6)
    static constexpr unsigned kUnits = 6, kStations = 2;
    static constexpr unsigned kCompletion = 16, kGprRenames = 12, kFprRenames = 8, kCrRenames = 8, kBranches = 4;
    static constexpr unsigned kQueue = 8;  // four in decode, four in dispatch (604UM 1.3.2)
    template <unsigned N> struct Ring {
        std::array<uint64_t, N> at{};  // when each entry is free again
        uint8_t next = 0;
        void take(uint64_t until) {
            at[next] = until;
            next = uint8_t(next + 1 == N ? 0 : next + 1);
        }
        // the n-th entry from the oldest
        uint64_t free(unsigned n = 0) const { return at[(next + n) % N]; }
    };
    template <unsigned Units> struct TimingOf {
        uint64_t clock = 0;    // the last completion
        uint64_t fetched = 0;  // the cycle the next instruction is fetched
        uint64_t dispatched = 0, retired = 0;
        uint8_t inFetch = 0, inDispatch = 0, inRetire = 0, used = 0;  // used: units given a word this cycle
        uint64_t interlock = 0;  // a move to ctr or lr, or a whole mtcrf, still to execute (604UM 6.4.7.1)
        std::array<uint64_t, Units> unit{};
        std::array<std::array<uint64_t, 2>, 2> began{};  // the single-cycle units' last two begins
        std::array<Ring<kStations>, Units> station{};
        Ring<kQueue> queue{};  // when the last eight words left for a unit
        Ring<kCompletion> completion{};
        Ring<kGprRenames> gprs{};
        Ring<kFprRenames> fprs{};
        Ring<kCrRenames> crs{};
        Ring<kBranches> branches{};
        std::array<uint64_t, kTracked> ready{};
    };
    using Timing = TimingOf<kUnits>;

    // the branch history table and the branch target address cache (604UM 6.4.4)
    struct Predictor {
        static constexpr unsigned kHistory = 512, kTargets = 64, kChains = 256;
        static constexpr uint8_t kNoEntry = 0xFF;
        std::array<uint8_t, kHistory> history{};  // 0 strongly not taken ... 3 strongly taken
        std::array<uint32_t, kTargets> from{}, to{};
        std::array<uint8_t, kTargets> chain{};  // the emulator's own index into the associative entries
        std::array<uint8_t, kChains> first{};
        uint8_t next = 0;                       // the entry replaced next
        std::array<bool, kTargets> held{};
        Predictor() { first.fill(kNoEntry); }
        static unsigned chainOf(uint32_t pc) { return (pc >> 2 ^ pc >> 10) & (kChains - 1); }
        unsigned find(uint32_t pc) const {
            unsigned i = first[chainOf(pc)];
            while (i != kNoEntry && from[i] != pc) i = chain[i];
            return i;
        }
        void drop(unsigned entry);
        void keep(uint32_t pc, uint32_t target);
        // the same guesses from here on: the entries in the order they are replaced
        bool same(const Predictor& o) const;
    };
};

using Ppc604 = Ppc60x<Ppc604Model>;
using Ppc604Vector = Ppc60xVector;
namespace msr604 = msr60x;

extern template class Ppc60x<Ppc604Model>;

// the 604 with 32 KB caches, a unit for cr logic, a readable clock ratio and four counters
struct Ppc604eModel : Ppc604Model {
    static constexpr bool k604e = true;
    // version $0009; revisions count from $0100 (604eUM 2.1.1)
    static constexpr uint32_t kPvr = 0x00090204u;
    static constexpr unsigned kSets = 256;  // 604eUM 3.1, 3.2
    static constexpr unsigned kCounters = 4;
    static constexpr unsigned kUnits = 7, kPipeWords = 172;
    using Timing = TimingOf<kUnits>;
};
using Ppc604e = Ppc60x<Ppc604eModel>;
// the faster 604ev is version $000A, as the enhanced 8600 and 9600's rom tests; its revision is chosen
inline constexpr uint32_t kPvr604ev = 0x000A0100u;
extern template class Ppc60x<Ppc604eModel>;

}  // namespace happymac
