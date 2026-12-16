#pragma once

#include <Windows.h>
#include <cstdint>
#include <optional>

namespace ScriptContext {
    std::optional<std::uintptr_t> findVtable(HANDLE process,
                                             std::uintptr_t moduleBase);
}
