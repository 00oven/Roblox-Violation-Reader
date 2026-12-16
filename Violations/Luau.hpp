#pragma once

#include <Windows.h>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

namespace Luau {
    inline constexpr std::uint32_t CleanValue = 0x7;

    class Reader {
    public:
        Reader(HANDLE process, std::uintptr_t moduleBase);

        std::optional<std::uint32_t> latest() const;

    private:
        void run(std::stop_token stop);

        HANDLE borrowedProcess_;
        std::uintptr_t moduleBase_;
        mutable std::mutex mutex_;
        std::optional<std::uint32_t> latest_;
        std::jthread worker_;
    };
}
