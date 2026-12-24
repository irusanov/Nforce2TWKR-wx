#ifndef SMIPORT_H
#define SMIPORT_H

// Finds the SMI command port of an nForce2 board. The MCP has it at PM I/O base
// + 2Eh and a scratch data register at + 2Fh. The BIOS picks the base: most
// boards use 4400h, Gigabyte uses 1400h.
// Include ols/OlsApiInitExt.h (or define the port functions) before this header.

#include <string>
#include <vector>

namespace SmiPort {

enum Source { NotFound, Acpi, Probe };

inline const char* SourceName(Source source) {
    return source == Acpi ? "ACPI" : source == Probe ? "probe" : "not found";
}

inline DWORD Dword(const BYTE* data) {
    return data[0] | data[1] << 8 | data[2] << 16 | (DWORD)data[3] << 24;
}

// SMI_CMD of an ACPI FADT, or 0 if the table or the port is not valid
inline WORD FromFadt(const BYTE* table, DWORD size) {
    if (size < 52 || memcmp(table, "FACP", 4) != 0) return 0;

    DWORD length = Dword(table + 4);
    if (length < 52 || length > size) return 0;

    BYTE sum = 0;
    for (DWORD i = 0; i < length; i++) sum += table[i];

    DWORD port = Dword(table + 48);
    // The data port follows, so FFFFh is not possible either
    return sum == 0 && port < 0xFFFF ? (WORD)port : 0;
}

// Windows keeps a copy of the FADT in HARDWARE\ACPI\FADT\<OEM>\<table>\<revision>.
// The WinRing0 driver only reads physical memory from C0000h to FFFFFh, the
// table itself is at the top of the RAM.
inline WORD FromRegistryKey(HKEY parent, const char* name, int depth) {
    HKEY key;
    if (RegOpenKeyExA(parent, name, 0, KEY_READ, &key) != ERROR_SUCCESS) return 0;

    WORD port = 0;
    char child[256];

    for (DWORD i = 0; !port; i++) {
        DWORD nameSize = sizeof(child), type = 0, size = 0;
        if (RegEnumValueA(key, i, child, &nameSize, NULL, &type, NULL, &size) != ERROR_SUCCESS) break;
        if (type != REG_BINARY || size < 52 || size > 4096) continue;

        std::vector<BYTE> table(size);
        if (RegQueryValueExA(key, child, NULL, NULL, &table[0], &size) == ERROR_SUCCESS) {
            port = FromFadt(&table[0], size);
        }
    }

    for (DWORD i = 0; !port && depth > 0; i++) {
        DWORD nameSize = sizeof(child);
        if (RegEnumKeyExA(key, i, child, &nameSize, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        port = FromRegistryKey(key, child, depth - 1);
    }

    RegCloseKey(key);
    return port;
}

inline WORD FromAcpi() {
    return FromRegistryKey(HKEY_LOCAL_MACHINE, "HARDWARE\\ACPI\\FADT", 3);
}

// Reads only: both registers keep their last value, an unused port floats at FFh
inline bool LooksLikeSmiPort(WORD port) {
    BYTE command, data, value;
    if (!ReadIoPortByteEx(port, &command) || !ReadIoPortByteEx(port + 1, &data)) return false;
    if (command == 0xFF && data == 0xFF) return false;

    for (int i = 0; i < 16; i++) {
        if (!ReadIoPortByteEx(port, &value) || value != command) return false;
        if (!ReadIoPortByteEx(port + 1, &value) || value != data) return false;
    }
    return true;
}

// Known ports, first match only, so at most one of them is written later
inline WORD FromProbe() {
    static const WORD ports[] = { 0x442E, 0x142E };
    DWORD id = 0;

    if (!ReadPciConfigDwordEx(0, 0, &id) || id != 0x01E010DE) return 0;
    for (size_t i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {
        if (LooksLikeSmiPort(ports[i])) return ports[i];
    }
    return 0;
}

inline WORD Find(Source& source) {
    WORD port = FromAcpi();
    source = Acpi;
    if (!port) {
        port = FromProbe();
        source = port ? Probe : NotFound;
    }
    return port;
}

// The handler only fits Award BIOSes. On an Award BIOS without it the command does nothing, but an
// AMI BIOS may use the command for something else, so nothing is sent there. Windows keeps the BIOS
// name in the registry, an unknown or missing name is not a reason to refuse (modified BIOSes).
inline bool IsAmiName(const std::string& name) {
    return name.find("American Megatrends") != std::string::npos ||
           name.find("AMIBIOS") != std::string::npos || name.find("A M I") != std::string::npos;
}

inline bool IsAmiBios() {
    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System", 0, KEY_READ, &key) != ERROR_SUCCESS) return false;

    char text[1024];
    DWORD size = sizeof(text), type = 0;
    bool ok = RegQueryValueExA(key, "SystemBiosVersion", NULL, &type, (BYTE*)text, &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok && size <= sizeof(text) && IsAmiName(std::string(text, size));
}

} // namespace SmiPort

#endif // SMIPORT_H
