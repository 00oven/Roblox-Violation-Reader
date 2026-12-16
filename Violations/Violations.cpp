#include <Windows.h>
#include <cstdlib>
#include <iostream>

#include "Hyperion.hpp"
#include "Luau.hpp"
#include "Process.hpp"

int main(int argc, char** argv) {
    const DWORD pid = argc > 1
        ? static_cast<DWORD>(std::strtoul(argv[1], nullptr, 0))
        : Process::findPid(L"RobloxPlayerBeta.exe");
    if (!pid) {
        std::cerr << "RobloxPlayerBeta.exe not found\n";
        return 1;
    }

    Process::Handle process(OpenProcess(
        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid));
    if (!process) {
        std::cerr << "Could not open process " << pid << '\n';
        return 1;
    }

    const auto hyperionBase = Process::moduleBase(pid, L"RobloxPlayerBeta.dll");
    if (!hyperionBase) {
        std::cerr << "RobloxPlayerBeta.dll not found in process " << pid << '\n';
        return 1;
    }

    const auto luauBase = Process::moduleBase(pid, L"RobloxPlayerBeta.exe");
    if (!luauBase) {
        std::cerr << "RobloxPlayerBeta.exe module not found in process "
                  << pid << '\n';
        return 1;
    }

    Luau::Reader luau(process.get(), luauBase);
    for (;;) {
        const auto hyperion = Hyperion::read(process.get(), hyperionBase);
        if (hyperion.status == Hyperion::Status::ReadFailed) {
            std::cerr << "Could not read Hyperion table\n";
            return 1;
        }
        if (hyperion.status == Hyperion::Status::InvalidIndex) {
            std::cerr << "Hyperion index out of range: "
                      << unsigned(hyperion.index) << '\n';
            return 1;
        }

        std::cout << "Hyperion Violations: 0x" << std::hex << hyperion.value
                  << (hyperion.value ? " (detected)" : " (clean)")
                  << " | Luau Violations: ";
        const auto reading = luau.latest();
        if (reading) {
            std::cout << "0x" << *reading
                      << (*reading == Luau::CleanValue ? " (clean)"
                                                       : " (detected)");
        } else {
            std::cout << "unavailable";
        }
        std::cout << std::dec << '\n' << std::flush;
        Sleep(1000);
    }
}
