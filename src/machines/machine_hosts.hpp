// machine_hosts.hpp - the families createMachine asks in turn
// references: none

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "happymac/machines/machine_host.hpp"

namespace happymac {

std::unique_ptr<MachineHost> createCompactHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createCompactLateHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createIiHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createIiLateHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createIivxHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createLcHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createQuadra700Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createCentrisHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createQuadra605Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createAvHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createPortableHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createPowerbook140Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createDuoHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createPowerbook500Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);
std::unique_ptr<MachineHost> createPowermacHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, std::vector<uint8_t>& card,
    unsigned cardSlot, size_t videoRamBytes);

}  // namespace happymac
