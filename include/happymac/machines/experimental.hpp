// experimental.hpp - what this emulator does that no macintosh did
// references: none; each feature is a labelled fiction

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "happymac/machines/machine_profile.hpp"

namespace happymac {

// each is off by default, labelled, and named in the title bar
// a fiction, never a fix: unfinished or unknown work goes elsewhere
struct Experimental {
    // more memory than the machine took, up to 64 GB
    bool memoryOverride = false;

    // the happymac display card: a nubus video card of any size
    // its registers and driver are ours; 24-bit mode fits the first megabyte
    bool displayCard = false;

    // a faster processor while the machine's time keeps the host's
    bool fasterProcessor = false;

    // a powerpc 603, 604 or 750 without its caches, pipeline and branch prediction worked out:
    // programs compute the same, each run of instructions in a fixed estimate of its time
    bool estimatedTiming = false;

    bool any() const { return memoryOverride || displayCard || fasterProcessor || estimatedTiming; }
};

// a 603, 604 or 750, whose cores have it
inline bool offersEstimatedTiming(const MachineProfile& p) {
    const std::string_view processor = p.processor;
    return processor.find("PowerPC") != processor.npos && processor.find("601") == processor.npos;
}

// one switch as the interface shows it; the list is the one place
struct ExperimentalFeature {
    const char* name;
    const char* detail;
    bool Experimental::*flag;
};

inline const std::vector<ExperimentalFeature>& experimentalFeatures() {
    static const std::vector<ExperimentalFeature> kFeatures = {
        {
            "Set a custom memory amount",
            // the rom sizes memory against real configurations only
            "Allows you to increase a machine's memory size up to 64 GB, not guaranteed to work on most models.",
            &Experimental::memoryOverride,
        },
        {
            "Set a custom display resolution",
            // our own nubus card; 24-bit mode offers what fits
            "Fits a custom display card that allows the machine to run on higher resolutions, enable 32-bit addressing for best results.",
            &Experimental::displayCard,
        },
        {
            "Faster processor",
            // each instruction costs a fraction of its cycles' time
            "Runs the processor faster than intended without simply speeding up the machine like what Turbo mode does, use this option if you encounter repeated keyboard inputs and issues in Turbo mode.",
            &Experimental::fasterProcessor,
        },
        {
            "Estimated processor timing",
            // the caches and the pipeline are left out
            "Estimates how long the processor's instructions take instead of working it out exactly. The machine is much lighter to run and keeps its real speed on more computers, but programs that measure the processor may give slightly different results.",
            &Experimental::estimatedTiming,
        },
    };
    return kFeatures;
}

// machines run on a stand-in for a chip whose program is unavailable
// listed apart, noted in settings, "[Experimental]" in the title
struct ExperimentalMachine {
    MachineKind kind;
    // why it differs from the real machine, one line each
    std::vector<const char*> reasons;
};

// shown while the faster processor is ticked: a rom that times its processor sees it
inline constexpr const char* kFasterProcessorWarningHeading = "Warning!";
inline constexpr const char* kFasterProcessorWarning =
    "The faster processor feature may cause some quirks to happen when doing certain actions! "
    "This feature may unintentionally break certain functions/checks that require the machine "
    "to run in real time (such issues include the machine reporting an incorrect BoxFlag due to "
    "the ROM checks determining which one to use based on machine speed). It is recommended to "
    "use this feature only when required.";

inline constexpr const char* kExperimentalMachineHeading = "This machine is experimental!";
inline constexpr const char* kExperimentalMachineLead =
    "This machine has been modelled/modified in a way that does not make it "
    "perform the same as real hardware, the following reasons why are listed "
    "below:";

inline const std::vector<ExperimentalMachine>& experimentalMachines() {
    static const std::vector<ExperimentalMachine> kMachines = {
        {
            // caboose's firmware is not public; egret's speaks the same protocol
            MachineKind::MacintoshQuadra900,
            {"Caboose substituted for Egret, Caboose firmware untested."},
        },
        {
            // the same caboose as the quadra 900
            MachineKind::MacintoshQuadra950,
            {"Caboose substituted for Egret, Caboose firmware untested."},
        },
        {
            // the power manager runs apple's program; only its mask rom is ours
            MachineKind::MacintoshPowerBookDuo210,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookDuo230,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookDuo250,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookDuo270c,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookDuo280,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookDuo280c,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook150,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            // its own power manager program was never dumped
            // the 190's stands in, under the duos' mask rom fiction
            MachineKind::MacintoshPowerBook520,
            {"Machine does not use its own Power Manager program.",
             "A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook520c,
            {"Machine does not use its own Power Manager program.",
             "A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook540,
            {"Machine does not use its own Power Manager program.",
             "A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook540c,
            {"Machine does not use its own Power Manager program.",
             "A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            // the 190's rom downloads its program; only the loader is ours
            MachineKind::MacintoshPowerBook190,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook190cs,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook5300,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook5300cs,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook5300c,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook5300ce,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookDuo2300c,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook1400cs_117,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook1400c_117,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook1400cs_133,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook1400c_133,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook1400cs_166,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook1400c_166,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook3400c_180,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook3400c_200,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBook3400c_240,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
        {
            MachineKind::MacintoshPowerBookG3,
            {"A custom Power Manager mask ROM written specifically for the emulator."},
        },
    };
    return kMachines;
}

// the entry for kind, or null for a real machine
inline const ExperimentalMachine* experimentalMachine(MachineKind kind) {
    for (const ExperimentalMachine& m : experimentalMachines())
        if (m.kind == kind) return &m;
    return nullptr;
}

// what to show while any of this is on; empty when none
inline std::string experimentalSummary(const Experimental& e) {
    std::string on;
    for (const ExperimentalFeature& f : experimentalFeatures()) {
        if (!(e.*(f.flag))) continue;
        if (!on.empty()) on += ", ";
        on += f.name;
    }
    return on;
}

}  // namespace happymac
