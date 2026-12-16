#include "ScriptContext.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <vector>

#include "Process.hpp"

namespace ScriptContext {
    namespace {
        constexpr char TypeName[] = ".?AVScriptContext@RBX@@";
        constexpr std::uint32_t LocatorSignature = 1;
        constexpr std::uintptr_t MaxDosHeaderOffset = 0x10000;
        constexpr std::size_t MaxSections = 96;

        struct LoadedSection {
            std::uint32_t rva;
            std::vector<std::uint8_t> bytes;
        };

        struct RttiImage {
            std::uint32_t imageSize = 0, textRva = 0, textSize = 0;
            std::vector<LoadedSection> sections;
        };

        struct TypeDescriptor {
            std::uintptr_t vfptr, spare;
            char name[1];
        };
        static_assert(offsetof(TypeDescriptor, name) == 0x10);

        struct CompleteObjectLocator {
            std::uint32_t signature, offset, cdOffset;
            std::uint32_t typeDescriptorRva, classDescriptorRva, selfRva;
        };
        static_assert(sizeof(CompleteObjectLocator) == 0x18);

        template<typename T>
        T readAt(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
            T value{};
            std::memcpy(&value, bytes.data() + offset, sizeof(value));
            return value;
        }

        std::optional<RttiImage> loadRttiImage(HANDLE process,
                                               std::uintptr_t moduleBase) {
            IMAGE_DOS_HEADER dos{};
            if (!Process::readValue(process, moduleBase, dos)
                || dos.e_magic != IMAGE_DOS_SIGNATURE
                || dos.e_lfanew <= 0
                || dos.e_lfanew > MaxDosHeaderOffset)
                return std::nullopt;

            IMAGE_NT_HEADERS64 nt{};
            if (!Process::readValue(process, moduleBase + dos.e_lfanew, nt)
                || nt.Signature != IMAGE_NT_SIGNATURE
                || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64
                || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC
                || nt.FileHeader.NumberOfSections == 0
                || nt.FileHeader.NumberOfSections > MaxSections)
                return std::nullopt;

            const auto count = static_cast<std::size_t>(
                nt.FileHeader.NumberOfSections);
            std::array<IMAGE_SECTION_HEADER, MaxSections> headers{};
            const auto headersRva = dos.e_lfanew + sizeof(DWORD)
                + sizeof(IMAGE_FILE_HEADER)
                + nt.FileHeader.SizeOfOptionalHeader;
            if (!Process::read(process, moduleBase + headersRva, headers.data(),
                               count * sizeof(IMAGE_SECTION_HEADER)))
                return std::nullopt;

            RttiImage image;
            image.imageSize = nt.OptionalHeader.SizeOfImage;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& header = headers[i];
                const auto size = header.Misc.VirtualSize
                    ? header.Misc.VirtualSize : header.SizeOfRawData;
                if (!size || header.VirtualAddress >= image.imageSize
                    || size > image.imageSize - header.VirtualAddress)
                    continue;

                const std::string_view name(
                    reinterpret_cast<const char*>(header.Name),
                    IMAGE_SIZEOF_SHORT_NAME);
                if (name.starts_with(".text")) {
                    image.textRva = header.VirtualAddress;
                    image.textSize = size;
                } else if (name.starts_with(".rdata")
                           || name.starts_with(".data")) {
                    LoadedSection section{header.VirtualAddress,
                                          std::vector<std::uint8_t>(size)};
                    if (Process::read(process,
                                      moduleBase + header.VirtualAddress,
                                      section.bytes.data(), size))
                        image.sections.push_back(std::move(section));
                }
            }
            if (!image.textSize) return std::nullopt;
            return image;
        }

        std::optional<std::size_t> findBytes(
            const std::vector<std::uint8_t>& data, std::size_t start,
            const void* pattern, std::size_t size) {
            if (!size || start >= data.size() || size > data.size() - start)
                return std::nullopt;

            const auto* bytes = static_cast<const std::uint8_t*>(pattern);
            const auto begin = data.begin()
                + static_cast<std::ptrdiff_t>(start);
            const auto match = std::search(begin, data.end(), bytes,
                                           bytes + size);
            if (match == data.end()) return std::nullopt;
            return static_cast<std::size_t>(match - data.begin());
        }

        template<typename Check>
        std::optional<std::uint32_t> scanSections(
            const std::vector<LoadedSection>& sections,
            std::size_t fieldOffset, const void* pattern, std::size_t size,
            Check check) {
            for (const auto& section : sections) {
                for (auto pos = findBytes(section.bytes, fieldOffset, pattern,
                                          size);
                     pos; pos = findBytes(section.bytes, *pos + 1, pattern,
                                          size)) {
                    const auto offset = *pos - fieldOffset;
                    if (check(section, offset))
                        return section.rva
                            + static_cast<std::uint32_t>(offset);
                }
            }
            return std::nullopt;
        }

        std::optional<std::uint32_t> findTypeDescriptor(
            const std::vector<LoadedSection>& sections,
            std::uintptr_t moduleBase, std::uint32_t imageSize) {
            constexpr auto nameOffset = offsetof(TypeDescriptor, name);
            return scanSections(sections, nameOffset, TypeName,
                                sizeof(TypeName),
                [&](const LoadedSection& section, std::size_t offset) {
                    if (offset + sizeof(TypeDescriptor) > section.bytes.size())
                        return false;
                    const auto td = readAt<TypeDescriptor>(section.bytes,
                                                           offset);
                    return td.spare == 0 && td.vfptr >= moduleBase
                        && td.vfptr - moduleBase < imageSize;
                });
        }

        std::optional<std::uint32_t> findPrimaryLocator(
            const std::vector<LoadedSection>& sections, std::uint32_t tdRva,
            std::uint32_t imageSize) {
            constexpr auto typeOffset =
                offsetof(CompleteObjectLocator, typeDescriptorRva);
            return scanSections(sections, typeOffset, &tdRva, sizeof(tdRva),
                [&](const LoadedSection& section, std::size_t offset) {
                    if (offset + sizeof(CompleteObjectLocator)
                        > section.bytes.size())
                        return false;
                    const auto col = readAt<CompleteObjectLocator>(
                        section.bytes, offset);
                    const auto locatorRva = section.rva
                        + static_cast<std::uint32_t>(offset);
                    return col.signature == LocatorSignature
                        && col.offset == 0
                        && col.typeDescriptorRva == tdRva
                        && col.classDescriptorRva != 0
                        && col.classDescriptorRva < imageSize
                        && col.selfRva == locatorRva;
                });
        }

        std::optional<std::uintptr_t> findVtableInImage(
            const std::vector<LoadedSection>& sections,
            std::uintptr_t moduleBase, std::uint32_t locatorRva,
            std::uintptr_t textStart, std::uintptr_t textEnd) {
            const auto locator = moduleBase + locatorRva;
            const auto refRva = scanSections(sections, 0, &locator,
                sizeof(locator),
                [&](const LoadedSection& section, std::size_t offset) {
                    const auto entryOffset = offset + sizeof(locator);
                    if (entryOffset + sizeof(std::uintptr_t)
                        > section.bytes.size())
                        return false;
                    const auto entry = readAt<std::uintptr_t>(
                        section.bytes, entryOffset);
                    return entry >= textStart && entry < textEnd;
                });
            return refRva
                ? std::optional<std::uintptr_t>(
                      moduleBase + *refRva + sizeof(locator))
                : std::nullopt;
        }
    }

    std::optional<std::uintptr_t> findVtable(HANDLE process,
                                             std::uintptr_t moduleBase) {
        const auto image = loadRttiImage(process, moduleBase);
        if (!image) return std::nullopt;

        const auto tdRva = findTypeDescriptor(image->sections, moduleBase,
                                              image->imageSize);
        if (!tdRva) return std::nullopt;

        const auto locatorRva = findPrimaryLocator(image->sections, *tdRva,
                                                   image->imageSize);
        if (!locatorRva) return std::nullopt;

        const auto textStart = moduleBase + image->textRva;
        return findVtableInImage(image->sections, moduleBase, *locatorRva,
                                 textStart, textStart + image->textSize);
    }
}
