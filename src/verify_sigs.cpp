#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "signatures.h"

namespace
{
const size_t kMaxSections = 96;
const size_t kMaxSignatureLength = 64;

bool MapVaToFileOffset(uint32_t va, uint32_t imageBase,
                       const IMAGE_SECTION_HEADER* sections, size_t sectionCount,
                       size_t length, long long* fileOffset)
{
    if (fileOffset == nullptr || va < imageBase)
    {
        return false;
    }

    const uint64_t rva = (uint64_t)(va - imageBase);
    for (size_t i = 0; i < sectionCount; ++i)
    {
        const IMAGE_SECTION_HEADER& section = sections[i];
        const uint64_t sectionStart = section.VirtualAddress;
        const uint64_t virtualSize = section.Misc.VirtualSize;
        const uint64_t rawSize = section.SizeOfRawData;
        const uint64_t sectionSpan = (virtualSize > rawSize) ? virtualSize : rawSize;
        const uint64_t sectionEnd = sectionStart + sectionSpan;

        if (rva >= sectionStart && rva < sectionEnd)
        {
            const uint64_t delta = rva - sectionStart;
            if (delta + (uint64_t)length > rawSize)
            {
                return false;
            }
            *fileOffset = (long long)section.PointerToRawData + (long long)delta;
            return true;
        }
    }

    return false;
}

void PrintBytes(const char* label, const uint8_t* bytes, size_t length)
{
    printf("      %s:", label);
    for (size_t i = 0; i < length; ++i)
    {
        printf(" %02X", (unsigned)bytes[i]);
    }
    printf("\n");
}
} // namespace

int main(int argc, char* argv[])
{
    const char* exePath = (argc > 1) ? argv[1] : "..\\Blur.exe";
    printf("Blur signature verifier\n");
    printf("Target: %s\n\n", exePath);

    FILE* file = nullptr;
    if (fopen_s(&file, exePath, "rb") != 0 || file == nullptr)
    {
        printf("ERROR: cannot open '%s'\n", exePath);
        return 2;
    }

    IMAGE_DOS_HEADER dosHeader;
    if (fread(&dosHeader, sizeof(dosHeader), 1, file) != 1 ||
        dosHeader.e_magic != IMAGE_DOS_SIGNATURE)
    {
        printf("ERROR: missing/invalid DOS header\n");
        fclose(file);
        return 2;
    }
    if (dosHeader.e_lfanew <= 0 || dosHeader.e_lfanew > 0x10000000)
    {
        printf("ERROR: implausible e_lfanew (0x%08X)\n", (unsigned)dosHeader.e_lfanew);
        fclose(file);
        return 2;
    }

    if (_fseeki64(file, (long long)dosHeader.e_lfanew, SEEK_SET) != 0)
    {
        printf("ERROR: seek to PE header failed\n");
        fclose(file);
        return 2;
    }

    DWORD peSignature = 0;
    if (fread(&peSignature, sizeof(peSignature), 1, file) != 1 || peSignature != IMAGE_NT_SIGNATURE)
    {
        printf("ERROR: missing/invalid PE signature\n");
        fclose(file);
        return 2;
    }

    IMAGE_FILE_HEADER fileHeader;
    if (fread(&fileHeader, sizeof(fileHeader), 1, file) != 1)
    {
        printf("ERROR: cannot read IMAGE_FILE_HEADER\n");
        fclose(file);
        return 2;
    }
    if (fileHeader.Machine != IMAGE_FILE_MACHINE_I386)
    {
        printf("ERROR: not a 32-bit x86 executable (Machine=0x%04X)\n", (unsigned)fileHeader.Machine);
        fclose(file);
        return 2;
    }
    if ((size_t)fileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER32))
    {
        printf("ERROR: optional header too small (%u bytes)\n", (unsigned)fileHeader.SizeOfOptionalHeader);
        fclose(file);
        return 2;
    }

    IMAGE_OPTIONAL_HEADER32 optionalHeader;
    if (fread(&optionalHeader, sizeof(optionalHeader), 1, file) != 1)
    {
        printf("ERROR: cannot read IMAGE_OPTIONAL_HEADER32\n");
        fclose(file);
        return 2;
    }
    if (optionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        printf("ERROR: optional header is not PE32 (Magic=0x%04X)\n", (unsigned)optionalHeader.Magic);
        fclose(file);
        return 2;
    }
    if (fileHeader.NumberOfSections == 0 ||
        (size_t)fileHeader.NumberOfSections > kMaxSections)
    {
        printf("ERROR: implausible section count (%u)\n", (unsigned)fileHeader.NumberOfSections);
        fclose(file);
        return 2;
    }

    const long long sectionTableOffset = (long long)dosHeader.e_lfanew +
                                         (long long)sizeof(DWORD) +
                                         (long long)sizeof(IMAGE_FILE_HEADER) +
                                         (long long)fileHeader.SizeOfOptionalHeader;
    if (_fseeki64(file, sectionTableOffset, SEEK_SET) != 0)
    {
        printf("ERROR: seek to section table failed\n");
        fclose(file);
        return 2;
    }

    IMAGE_SECTION_HEADER sections[kMaxSections];
    for (WORD i = 0; i < fileHeader.NumberOfSections; ++i)
    {
        if (fread(&sections[i], sizeof(IMAGE_SECTION_HEADER), 1, file) != 1)
        {
            printf("ERROR: cannot read section header %u\n", (unsigned)i);
            fclose(file);
            return 2;
        }
    }

    printf("ImageBase=0x%08X  Sections=%u  Signatures=%u\n\n",
           (unsigned)optionalHeader.ImageBase,
           (unsigned)fileHeader.NumberOfSections,
           (unsigned)kAllSignaturesCount);

    size_t passed = 0;
    for (size_t i = 0; i < kAllSignaturesCount; ++i)
    {
        const PatchSignature& signature = kAllSignatures[i];
        if (signature.len == 0 || signature.len > kMaxSignatureLength)
        {
            printf("FAIL  %-38s VA=0x%08X  (invalid signature length)\n",
                   signature.name, (unsigned)signature.va);
            continue;
        }

        long long fileOffset = 0;
        if (!MapVaToFileOffset((uint32_t)signature.va, (uint32_t)optionalHeader.ImageBase,
                               sections, fileHeader.NumberOfSections, signature.len, &fileOffset))
        {
            printf("FAIL  %-38s VA=0x%08X  (VA is not backed by file data)\n",
                   signature.name, (unsigned)signature.va);
            continue;
        }

        uint8_t actual[kMaxSignatureLength];
        if (_fseeki64(file, fileOffset, SEEK_SET) != 0 ||
            fread(actual, 1, signature.len, file) != signature.len)
        {
            printf("FAIL  %-38s VA=0x%08X  file=0x%08llX  (read failed)\n",
                   signature.name, (unsigned)signature.va, (unsigned long long)fileOffset);
            continue;
        }

        if (memcmp(actual, signature.bytes, signature.len) == 0)
        {
            printf("PASS  %-38s VA=0x%08X  file=0x%08llX\n",
                   signature.name, (unsigned)signature.va, (unsigned long long)fileOffset);
            ++passed;
        }
        else
        {
            printf("FAIL  %-38s VA=0x%08X  file=0x%08llX\n",
                   signature.name, (unsigned)signature.va, (unsigned long long)fileOffset);
            PrintBytes("expected", signature.bytes, signature.len);
            PrintBytes("actual  ", actual, signature.len);
        }
    }

    fclose(file);
    file = nullptr;

    printf("\n%u/%u signatures match.\n", (unsigned)passed, (unsigned)kAllSignaturesCount);
    if (passed != kAllSignaturesCount)
    {
        printf("RESULT: FAIL\n");
        return 1;
    }

    printf("RESULT: PASS\n");
    return 0;
}
