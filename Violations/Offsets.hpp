#pragma once

#include <cstddef>
#include <cstdint>

namespace Offsets {
    namespace Hyperion {
        constexpr std::uintptr_t ViolationTable = 0x118EF98;
        constexpr std::size_t Index = 0x10;
        constexpr std::size_t Slots = 0x13;
        constexpr std::size_t SlotCount = 8;
        constexpr std::size_t SlotSize = 4;
        constexpr std::size_t XorKey = 0x39;
        constexpr std::size_t ReadSize = XorKey + SlotSize;
    }

    namespace Luau {
        constexpr std::uintptr_t GlobalState = 0x438;
        constexpr std::uintptr_t ActorState = 0x758;
        constexpr std::uintptr_t LuaGlobal = 0x20;
        constexpr std::uintptr_t RegistryFree = 0x630;
    }
}
