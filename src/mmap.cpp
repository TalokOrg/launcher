#include "pch.h"

void* ManualMapDll(const std::vector<char>& dllBytes) {
    if (dllBytes.size() < sizeof(IMAGE_DOS_HEADER)) return nullptr;

    const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(dllBytes.data());
    if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;

    const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS*>(dllBytes.data() + dosHeader->e_lfanew);
    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    void* imageBase = VirtualAlloc(nullptr, ntHeaders->OptionalHeader.SizeOfImage, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!imageBase) return nullptr;

    RtlCopyMemory(imageBase, dllBytes.data(), ntHeaders->OptionalHeader.SizeOfHeaders);

    const auto* sectionHeader = IMAGE_FIRST_SECTION(ntHeaders);
    for (WORD i = 0; i < ntHeaders->FileHeader.NumberOfSections; ++i) {
        if (sectionHeader[i].SizeOfRawData > 0) {
            void* sectionDest = reinterpret_cast<BYTE*>(imageBase) + sectionHeader[i].VirtualAddress;
            const void* sectionSrc = dllBytes.data() + sectionHeader[i].PointerToRawData;
            RtlCopyMemory(sectionDest, sectionSrc, sectionHeader[i].SizeOfRawData);
        }
    }

    const auto& relocationDir = ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (relocationDir.Size > 0 && relocationDir.VirtualAddress > 0) {
        auto delta = reinterpret_cast<ULONG_PTR>(imageBase) - ntHeaders->OptionalHeader.ImageBase;
        auto* reloc = reinterpret_cast<IMAGE_BASE_RELOCATION*>(reinterpret_cast<BYTE*>(imageBase) + relocationDir.VirtualAddress);

        while (reloc->VirtualAddress > 0) {
            DWORD entriesCount = (reloc->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            auto* relativeInfo = reinterpret_cast<WORD*>(reloc + 1);

            for (DWORD i = 0; i < entriesCount; ++i) {
                if ((relativeInfo[i] >> 12) == IMAGE_REL_BASED_DIR64) {
                    auto* patchAddr = reinterpret_cast<ULONG_PTR*>(reinterpret_cast<BYTE*>(imageBase) + reloc->VirtualAddress + (relativeInfo[i] & 0xFFF));
                    *patchAddr += delta;
                }
                else if ((relativeInfo[i] >> 12) == IMAGE_REL_BASED_HIGHLOW) {
                    auto* patchAddr = reinterpret_cast<DWORD*>(reinterpret_cast<BYTE*>(imageBase) + reloc->VirtualAddress + (relativeInfo[i] & 0xFFF));
                    *patchAddr += static_cast<DWORD>(delta);
                }
            }
            reloc = reinterpret_cast<IMAGE_BASE_RELOCATION*>(reinterpret_cast<BYTE*>(reloc) + reloc->SizeOfBlock);
        }
    }

    const auto& importDir = ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (importDir.Size > 0 && importDir.VirtualAddress > 0) {
        auto* importDesc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(reinterpret_cast<BYTE*>(imageBase) + importDir.VirtualAddress);

        while (importDesc->Name > 0) {
            const char* moduleName = reinterpret_cast<const char*>(reinterpret_cast<BYTE*>(imageBase) + importDesc->Name);
            HMODULE hMod = GetModuleHandleA(moduleName);
            if (!hMod) {
                hMod = LoadLibraryA(moduleName);
            }

            if (hMod) {
                auto* thunkRef = reinterpret_cast<ULONG_PTR*>(reinterpret_cast<BYTE*>(imageBase) + (importDesc->OriginalFirstThunk ? importDesc->OriginalFirstThunk : importDesc->FirstThunk));
                auto* funcRef = reinterpret_cast<ULONG_PTR*>(reinterpret_cast<BYTE*>(imageBase) + importDesc->FirstThunk);

                while (*thunkRef > 0) {
                    if (IMAGE_SNAP_BY_ORDINAL(*thunkRef)) {
                        *funcRef = reinterpret_cast<ULONG_PTR>(GetProcAddress(hMod, reinterpret_cast<LPCSTR>(IMAGE_ORDINAL(*thunkRef))));
                    } else {
                        auto* nameData = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(reinterpret_cast<BYTE*>(imageBase) + (*thunkRef));
                        *funcRef = reinterpret_cast<ULONG_PTR>(GetProcAddress(hMod, nameData->Name));
                    }
                    ++thunkRef;
                    ++funcRef;
                }
            }
            ++importDesc;
        }
    }

    if (ntHeaders->OptionalHeader.AddressOfEntryPoint > 0) {
        using DllMainFn = BOOL(WINAPI*)(HINSTANCE, DWORD, LPVOID);
        auto entryPoint = reinterpret_cast<DllMainFn>(reinterpret_cast<BYTE*>(imageBase) + ntHeaders->OptionalHeader.AddressOfEntryPoint);
        entryPoint(reinterpret_cast<HINSTANCE>(imageBase), DLL_PROCESS_ATTACH, nullptr);
    }

    return imageBase;
}

void* GetExportByOrdinal(void* imageBase, WORD ordinal) {
    if (!imageBase) return nullptr;

    const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
    const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(imageBase) + dosHeader->e_lfanew);

    const auto& exportDirData = ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (exportDirData.Size == 0 || exportDirData.VirtualAddress == 0) return nullptr;

    const auto* exportDesc = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(reinterpret_cast<const BYTE*>(imageBase) + exportDirData.VirtualAddress);

    DWORD ordinalBase = exportDesc->Base;
    if (ordinal < ordinalBase || ordinal >= ordinalBase + exportDesc->NumberOfFunctions) return nullptr;

    DWORD functionIndex = ordinal - ordinalBase;
    const auto* functions = reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(imageBase) + exportDesc->AddressOfFunctions);

    DWORD funcRva = functions[functionIndex];
    if (funcRva >= exportDirData.VirtualAddress && funcRva < exportDirData.VirtualAddress + exportDirData.Size) return nullptr;

    return reinterpret_cast<BYTE*>(imageBase) + funcRva;
}
