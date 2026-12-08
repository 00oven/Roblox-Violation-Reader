#pragma once

#include <Windows.h>
#include <cstdint>

namespace Hyperion {
    enum class Status { Ok, ReadFailed, InvalidIndex };

    struct Result {
        Status status;
        std::uint32_t value;
        std::uint8_t index;
    };

    Result read(HANDLE process, std::uintptr_t moduleBase);
}
