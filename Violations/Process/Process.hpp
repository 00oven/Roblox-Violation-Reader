#pragma once

#include <Windows.h>
#include <TlHelp32.h>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <memory>

namespace Process {
    struct HandleCloser {
        void operator()(HANDLE handle) const noexcept {
            if (handle) CloseHandle(handle);
        }
    };

    using Handle = std::unique_ptr<void, HandleCloser>;

    inline DWORD findPid(const wchar_t* name) {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return 0;

        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        DWORD pid = 0;
        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (_wcsicmp(entry.szExeFile, name) == 0) {
                    pid = entry.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return pid;
    }

    inline std::uintptr_t moduleBase(DWORD pid, const wchar_t* name) {
        HANDLE snapshot = CreateToolhelp32Snapshot(
            TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot == INVALID_HANDLE_VALUE) return 0;

        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        std::uintptr_t base = 0;
        if (Module32FirstW(snapshot, &entry)) {
            do {
                if (_wcsicmp(entry.szModule, name) == 0) {
                    base = reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
                    break;
                }
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return base;
    }

    inline bool read(HANDLE handle, std::uintptr_t address, void* data,
                     std::size_t size) {
        SIZE_T received = 0;
        return ReadProcessMemory(handle, reinterpret_cast<LPCVOID>(address),
                                 data, size, &received) && received == size;
    }
}
