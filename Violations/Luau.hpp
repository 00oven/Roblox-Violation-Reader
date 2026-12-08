#pragma once

#include <Windows.h>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

namespace Luau {
    class Reader {
    public:
        Reader(HANDLE process, std::uintptr_t moduleBase);
        Reader(const Reader&) = delete;
        Reader& operator=(const Reader&) = delete;

        std::optional<std::uint32_t> latest() const;

    private:
        void run(std::stop_token stop);

        HANDLE process_;
        std::uintptr_t moduleBase_;
        mutable std::mutex mutex_;
        std::optional<std::uint32_t> latest_;
        std::jthread worker_;
    };
}
