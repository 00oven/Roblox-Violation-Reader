#include "Hyperion.hpp"

#include <array>

#include "Offsets.hpp"
#include "Process.hpp"

namespace Hyperion {
    namespace {
        constexpr unsigned RotateRightBits = 5;
    }

    Result read(HANDLE process, std::uintptr_t moduleBase) {
        std::array<std::uint8_t, Offsets::Hyperion::ReadSize> table{};
        if (!Process::read(process, moduleBase + Offsets::Hyperion::ViolationTable,
                           table.data(), table.size())) {
            return {Status::ReadFailed, 0, 0};
        }

        const auto index = table[Offsets::Hyperion::Index];
        if (index >= Offsets::Hyperion::SlotCount) {
            return {Status::InvalidIndex, 0, index};
        }

        std::uint32_t value = 0;
        for (std::size_t i = 0; i < Offsets::Hyperion::SlotSize; ++i) {
            auto byte = table[Offsets::Hyperion::Slots
                + index * Offsets::Hyperion::SlotSize + i];
            byte ^= table[Offsets::Hyperion::XorKey + i];
            byte = static_cast<std::uint8_t>(
                (byte >> RotateRightBits) | (byte << (8 - RotateRightBits)));
            value |= static_cast<std::uint32_t>(byte) << (i * 8);
        }
        return {Status::Ok, value, index};
    }
}
