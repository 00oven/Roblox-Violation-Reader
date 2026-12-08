#include "Luau.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <vector>

#include "Offsets.h"
#include "Process/Process.hpp"

static_assert(sizeof(void*) == 8, "Luau reader requires x64");

namespace {
    constexpr std::uintptr_t MinAddress = 0x10000;
    constexpr std::uintptr_t MaxAddress = 0x00007FFFFFFE0000ULL;
    constexpr std::size_t ChunkSize = 4 * 1024 * 1024;

    template<typename T>
    bool read(HANDLE process, std::uintptr_t address, T& value) {
        return Process::read(process, address, &value, sizeof(value));
    }

    bool isPointer(std::uintptr_t value) {
        return value >= MinAddress && value < MaxAddress;
    }

    bool isLuaState(HANDLE process, std::uintptr_t state) {
        if (!isPointer(state)) return false;

        std::uintptr_t global = 0;
        std::uint32_t flags = 0;
        return read(process, state + Offsets::Luau::LuaGlobal, global)
            && isPointer(global)
            && read(process, global + Offsets::Luau::RegistryFree, flags);
    }

    bool decodeState(HANDLE process, std::uintptr_t address,
                     std::uintptr_t& state) {
        state = 0;
        std::uint64_t encoded = 0;
        if (!read(process, address, encoded)) return false;
        if (!encoded) return true;

        const auto key = static_cast<std::uint32_t>(address);
        const auto low = static_cast<std::uint32_t>(encoded);
        const auto high = static_cast<std::uint32_t>(encoded >> 32);
        const std::array<std::uintptr_t, 3> candidates = {
            (static_cast<std::uintptr_t>(high - key) << 32) | (low - key),
            (static_cast<std::uintptr_t>(high ^ key) << 32) | (low ^ key),
            (static_cast<std::uintptr_t>(key - high) << 32) | (key - low)
        };

        for (auto candidate : candidates) {
            if (isLuaState(process, candidate)) {
                state = candidate;
                return true;
            }
        }
        return false;
    }

    bool isReadable(const MEMORY_BASIC_INFORMATION& region) {
        if (region.State != MEM_COMMIT || region.Type == MEM_IMAGE
            || (region.Protect & PAGE_GUARD)) return false;

        switch (region.Protect & 0xFF) {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
        }
    }

    std::vector<std::uintptr_t> findScriptContexts(HANDLE process,
                                                    std::uintptr_t moduleBase,
                                                    std::stop_token stop) {
        std::vector<std::uintptr_t> contexts;
        std::vector<std::uint8_t> buffer(ChunkSize);
        const auto vtable = moduleBase + Offsets::Luau::ScriptContextVtable;

        for (std::uintptr_t address = MinAddress;
             address < MaxAddress && !stop.stop_requested();) {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQueryEx(process, reinterpret_cast<LPCVOID>(address),
                                &region, sizeof(region))) break;

            const auto start = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
            const auto size = static_cast<std::uintptr_t>(region.RegionSize);
            if (!size || start + size <= address) break;

            if (isReadable(region)) {
                for (std::uintptr_t offset = 0;
                     offset < size && !stop.stop_requested(); offset += ChunkSize) {
                    const auto length = static_cast<SIZE_T>(
                        std::min<std::uintptr_t>(ChunkSize, size - offset));
                    SIZE_T received = 0;
                    ReadProcessMemory(process, reinterpret_cast<LPCVOID>(start + offset),
                                      buffer.data(), length, &received);

                    for (std::size_t i = 0; i + sizeof(vtable) <= received;
                         i += sizeof(vtable)) {
                        std::uintptr_t value = 0;
                        std::memcpy(&value, buffer.data() + i, sizeof(value));
                        if (value != vtable) continue;

                        const auto context = start + offset + i;
                        std::uintptr_t state = 0;
                        if (decodeState(process, context + Offsets::Luau::GlobalState,
                                        state) && state
                            && std::find(contexts.begin(), contexts.end(), context)
                                == contexts.end()) {
                            contexts.push_back(context);
                        }
                    }
                }
            }
            address = start + size;
        }
        return contexts;
    }

    std::optional<std::uint32_t> readStateBits(HANDLE process,
                                               std::uintptr_t address,
                                               bool allowEmpty) {
        std::uintptr_t state = 0;
        if (!decodeState(process, address, state)) return std::nullopt;
        if (!state) {
            if (allowEmpty) return 0x7u;
            return std::nullopt;
        }

        std::uintptr_t global = 0;
        std::uint32_t flags = 0;
        if (!read(process, state + Offsets::Luau::LuaGlobal, global)
            || !isPointer(global)
            || !read(process, global + Offsets::Luau::RegistryFree, flags)) {
            return std::nullopt;
        }
        return (flags >> 28) & 0x7u;
    }

    std::optional<std::uint32_t> readContext(HANDLE process,
                                             std::uintptr_t context) {
        const auto global = readStateBits(
            process, context + Offsets::Luau::GlobalState, false);
        const auto actor = readStateBits(
            process, context + Offsets::Luau::ActorState, true);
        if (!global || !actor) return std::nullopt;
        return *global & *actor;
    }
}

namespace Luau {
    Reader::Reader(HANDLE process, std::uintptr_t moduleBase)
        : process_(process), moduleBase_(moduleBase),
          worker_([this](std::stop_token stop) { run(stop); }) {}

    std::optional<std::uint32_t> Reader::latest() const {
        std::lock_guard lock(mutex_);
        return latest_;
    }

    void Reader::run(std::stop_token stop) {
        std::vector<std::uintptr_t> contexts;
        while (!stop.stop_requested()) {
            if (contexts.empty()) {
                contexts = findScriptContexts(process_, moduleBase_, stop);
            }

            std::optional<std::uint32_t> result;
            if (!contexts.empty() && !stop.stop_requested()) {
                std::uint32_t bits = 0x7;
                std::size_t count = 0;
                for (auto context : contexts) {
                    const auto value = readContext(process_, context);
                    if (!value) break;
                    bits &= *value;
                    ++count;
                }
                if (count == contexts.size()) {
                    result = bits;
                } else {
                    contexts.clear();
                }
            }

            {
                std::lock_guard lock(mutex_);
                latest_ = result;
            }
            std::this_thread::sleep_for(
                result ? std::chrono::seconds(1) : std::chrono::milliseconds(500));
        }
    }
}
