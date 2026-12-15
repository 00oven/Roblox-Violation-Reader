#pragma once

#include <cstddef>
#include <cstdint>

namespace Offsets {
    namespace Hyperion {
        constexpr std::uintptr_t ViolationTable = 0x52CEE;
        constexpr std::size_t Index = 0x7;
        constexpr std::size_t Slots = 0xB;
        constexpr std::size_t SlotCount = 7;
        constexpr std::size_t SlotSize = 4;
        constexpr std::size_t ReadSize = Slots + SlotCount * SlotSize;
    }

    namespace Luau {
        constexpr std::uintptr_t GlobalState = 0x438;
        constexpr std::uintptr_t ActorState = 0x758;
        constexpr std::uintptr_t LuaGlobal = 0x20;
        constexpr std::uintptr_t RegistryFree = 0x630;
        constexpr std::uintptr_t ScriptContextVtable = 0x7566198;
    }
}
