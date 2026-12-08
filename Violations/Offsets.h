#pragma once

#include <cstddef>
#include <cstdint>

namespace Offsets {
    namespace Hyperion {
        constexpr std::uintptr_t ViolationTable = 0x38A00;
        constexpr std::size_t Index = 0x8;
        constexpr std::size_t Slots = 0xD;
        constexpr std::size_t SlotCount = 3;
        constexpr std::size_t SlotSize = 4;
        constexpr std::size_t ReadSize = Slots + SlotCount * SlotSize;
    }

    namespace Luau {
        constexpr std::uintptr_t GlobalState = 0x4C0;
        constexpr std::uintptr_t ActorState = 0x7E0;
        constexpr std::uintptr_t LuaGlobal = 0x18;
        constexpr std::uintptr_t RegistryFree = 0x630;
        constexpr std::uintptr_t ScriptContextVtable = 0x742C370;
    }
}
