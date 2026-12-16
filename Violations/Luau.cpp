#include "Luau.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <vector>

#include "Offsets.hpp"
#include "Process.hpp"
#include "ScriptContext.hpp"

static_assert(sizeof(void*) == 8, "Luau reader requires x64");

namespace {
    constexpr std::uintptr_t MinAddress = 0x10000;
    constexpr std::uintptr_t MaxAddress = 0x00007FFFFFFE0000ULL;
    constexpr std::size_t ChunkSize = 4 * 1024 * 1024;
    constexpr unsigned ViolationShift = 28;
    constexpr auto ReadyPollInterval = std::chrono::seconds(1);
    constexpr auto UnavailablePollInterval = std::chrono::milliseconds(500);
    constexpr auto ResolveRetryInterval = std::chrono::seconds(10);

    bool isPointer(std::uintptr_t value) {
        return value >= MinAddress && value < MaxAddress;
    }

    std::optional<std::uint32_t> readLuaFlags(
        HANDLE process, std::uintptr_t state) {
        std::uintptr_t global = 0;
        std::uint32_t flags = 0;
        if (!Process::readValue(process, state + Offsets::Luau::LuaGlobal,
                                global)
            || !isPointer(global)
            || !Process::readValue(process,
                                   global + Offsets::Luau::RegistryFree, flags))
            return std::nullopt;
        return flags;
    }

    bool isLuaState(HANDLE process, std::uintptr_t state) {
        return isPointer(state) && readLuaFlags(process, state).has_value();
    }

    bool decodeState(HANDLE process, std::uintptr_t address,
                     std::uintptr_t& state) {
        state = 0;
        std::uint64_t encoded = 0;
        if (!Process::readValue(process, address, encoded)) return false;
        if (!encoded) return true;

        const auto key = static_cast<std::uint32_t>(address);
        const auto low = static_cast<std::uint32_t>(encoded);
        const auto high = static_cast<std::uint32_t>(encoded >> 32);
        const std::array<std::uintptr_t, 3> candidates = {
            (static_cast<std::uintptr_t>(high - key) << 32) | (low - key),
            (static_cast<std::uintptr_t>(high ^ key) << 32) | (low ^ key),
            (static_cast<std::uintptr_t>(key - high) << 32) | (key - low)
        };
        for (const auto candidate : candidates) {
            if (!isLuaState(process, candidate)) continue;
            state = candidate;
            return true;
        }
        return false;
    }

    bool isReadable(const MEMORY_BASIC_INFORMATION& region) {
        if (region.State != MEM_COMMIT || region.Type == MEM_IMAGE
            || (region.Protect & PAGE_GUARD))
            return false;

        switch (region.Protect & 0xFF) {
        case PAGE_READONLY: case PAGE_READWRITE: case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ: case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
        }
    }

    std::vector<std::uintptr_t> findScriptContexts(HANDLE process,
                                                    std::uintptr_t vtable,
                                                    std::stop_token stop) {
        std::vector<std::uintptr_t> contexts;
        std::vector<std::uint8_t> buffer(ChunkSize);

        for (std::uintptr_t address = MinAddress;
             address < MaxAddress && !stop.stop_requested();) {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQueryEx(process, reinterpret_cast<LPCVOID>(address),
                                &region, sizeof(region)))
                break;

            const auto start = reinterpret_cast<std::uintptr_t>(
                region.BaseAddress);
            const auto size = static_cast<std::uintptr_t>(region.RegionSize);
            if (!size || start + size <= address) break;

            if (isReadable(region)) {
                for (std::uintptr_t offset = 0;
                     offset < size && !stop.stop_requested();
                     offset += ChunkSize) {
                    const auto length = static_cast<SIZE_T>(
                        std::min<std::uintptr_t>(ChunkSize, size - offset));
                    SIZE_T received = 0;
                    ReadProcessMemory(
                        process, reinterpret_cast<LPCVOID>(start + offset),
                        buffer.data(), length, &received);

                    for (std::size_t i = 0; i + sizeof(vtable) <= received;
                         i += sizeof(vtable)) {
                        std::uintptr_t value = 0;
                        std::memcpy(&value, buffer.data() + i, sizeof(value));
                        if (value != vtable) continue;

                        const auto context = start + offset + i;
                        std::uintptr_t state = 0;
                        if (decodeState(
                                process, context + Offsets::Luau::GlobalState,
                                state)
                            && state
                            && std::find(contexts.begin(), contexts.end(),
                                         context) == contexts.end())
                            contexts.push_back(context);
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
        if (!state)
            return allowEmpty ? std::optional<std::uint32_t>(Luau::CleanValue)
                              : std::nullopt;

        const auto flags = readLuaFlags(process, state);
        return flags
            ? std::optional<std::uint32_t>(
                  (*flags >> ViolationShift) & Luau::CleanValue)
            : std::nullopt;
    }

    std::optional<std::uint32_t> readContext(HANDLE process,
                                             std::uintptr_t context) {
        const auto global = readStateBits(
            process, context + Offsets::Luau::GlobalState, false);
        const auto actor = readStateBits(
            process, context + Offsets::Luau::ActorState, true);
        return global && actor
            ? std::optional<std::uint32_t>(*global & *actor)
            : std::nullopt;
    }
}

namespace Luau {
    Reader::Reader(HANDLE process, std::uintptr_t moduleBase)
        : borrowedProcess_(process), moduleBase_(moduleBase),
          worker_([this](std::stop_token stop) { run(stop); }) {}

    std::optional<std::uint32_t> Reader::latest() const {
        std::lock_guard lock(mutex_);
        return latest_;
    }

    void Reader::run(std::stop_token stop) {
        std::vector<std::uintptr_t> contexts;
        std::uintptr_t vtable = 0;
        auto nextResolve = std::chrono::steady_clock::now();
        while (!stop.stop_requested()) {
            const auto now = std::chrono::steady_clock::now();
            if (!vtable && now >= nextResolve) {
                vtable = ScriptContext::findVtable(borrowedProcess_, moduleBase_)
                    .value_or(0);
                if (!vtable)
                    nextResolve = now + ResolveRetryInterval;
            }
            if (contexts.empty() && vtable)
                contexts = findScriptContexts(borrowedProcess_, vtable, stop);

            std::optional<std::uint32_t> result;
            if (!contexts.empty() && !stop.stop_requested()) {
                std::uint32_t bits = CleanValue;
                const bool ok = std::all_of(contexts.begin(), contexts.end(),
                    [&](std::uintptr_t context) {
                        const auto value = readContext(borrowedProcess_,
                                                       context);
                        if (!value) return false;
                        bits &= *value;
                        return true;
                    });
                if (ok) result = bits;
                else contexts.clear();
            }

            {
                std::lock_guard lock(mutex_);
                latest_ = result;
            }
            std::this_thread::sleep_for(
                result ? ReadyPollInterval : UnavailablePollInterval);
        }
    }
}
