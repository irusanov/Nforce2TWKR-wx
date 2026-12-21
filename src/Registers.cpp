#include "Registers.h"
#include "Constants.h"
#include "components/TTimingComboBox.h"
#include "components/TAdvancedEdit.h"

int Registers::GetIndexByCAS(unsigned int value) {
    // CAS is bits [5:4], bit 6 is Half Latency toggle
    // CAS 2.0 = 010 2
    // CAS 2.5 = 110 5
    // CAS 3.0 = 011 3
    // 001, 101 and 111 are reserved

    if (value == 2)
        return 0; // CAS 2.0
    if (value == 6)
        return 1; // CAS 2.5
    if (value == 3)
        return 2; // CAS 3.0

    return -1;
}

void Registers::ReadTimings(const struct timing_def_t* table, int size) {
    timing_def_t def;
    unsigned int pciAddress, regValue, value;
    TTimingComboBox* combo;
    string name;

    for (int i = 0; i < size; i++) {
        name = table[i].name;
        def = Utils::GetDefByName(table, size, name);
        combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName(name));

        if (combo != nullptr && combo != 0 && sizeof(def) > 0) {

            pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
            regValue = Utils::ReadPciReg(pciAddress);
            value = Utils::GetBits(regValue, def.offset, def.bits);

            if (name == "CAS") {
                ((TTimingComboBox *)combo)->SetValue(GetIndexByCAS(value));
            } else {
                ((TTimingComboBox *)combo)->SetValue(value);
            }
        }
    }
}

void Registers::ReadRomsipValues(const struct timing_def_t* table, int size) {
    timing_def_t def;
    unsigned int pciAddress, regValue, value;
    TAdvancedEdit* box;
    string name;

    for (int i = 0; i < size; i++) {
        name = table[i].name;
        def = Utils::GetDefByName(table, size, name);
        box = static_cast<TAdvancedEdit *>(wxFrame::FindWindowByName(name));

        if (box != nullptr && box != 0 && sizeof(def) > 0) {
            pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
            regValue = Utils::ReadPciReg(pciAddress);
            value = Utils::GetBits(regValue, def.offset, def.bits);

            box->SetValue(Utils::ByteToHexString(value));
            // box->InitialValue = box->Text;
        }
    }
}

// Timings that are read-only or need a custom write (WriteBusDisconnect, WriteBurstMode,
// WriteDriveStrengthMode), same list as in the VCL version
static const string timingsToSkip[] = {
    "CAS", "CR", "HALTDisconnect", "STPGNTDisconnect", "BurstMode", "DriveStrengthMode"
};

void Registers::WriteTimings(const struct timing_def_t* table, int size, bool doubled) {
    timing_def_t def;
    unsigned int pciAddress, regValue, value, bits;
    TTimingComboBox* combo;
    string name;

    for (int i = 0; i < size; i++) {
        name = table[i].name;

        // Skip if timing requires a custom write
        if (Utils::Contains(timingsToSkip, COUNT_OF(timingsToSkip), name)) {
            continue;
        }

        combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName(name));

        if (combo != nullptr && combo != 0 && ((TTimingComboBox *)combo)->IsChanged()) {
            def = Utils::GetDefByName(table, size, name);
            bits = def.bits;

            // Custom value lists (TREF, latency timers) hold the register value itself
            // as the item text, the others use the item index
            if (combo->IsCustomValue()) {
                int custom = combo->GetValue();
                if (custom < 0) {
                    continue;
                }
                value = static_cast<unsigned int>(custom);
            } else {
                value = combo->GetSelection();
            }

            if (doubled) {
                value = (value << 4) | value;
                bits *= 2;
            }

            pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
            regValue = Utils::ReadPciReg(pciAddress);
            regValue = Utils::SetBits(regValue, def.offset, bits, value);
            Utils::WritePciReg(pciAddress, regValue);
        }
    }
}

void Registers::ReadDimmDrive(const struct dimm_drive_def_t* table, int size) {
    for (int i = 0; i < size; i++) {
        TTimingComboBox* combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName(table[i].name));

        if (combo != nullptr) {
            unsigned int pciAddress = Utils::MakePciAddress(0, 0, table[i].fn, table[i].regs[0]);
            unsigned int regValue = Utils::ReadPciReg(pciAddress);
            combo->SetValue(Utils::GetBits(regValue, table[i].offsets[0], 4));
        }
    }
}

void Registers::WriteDimmDrive(const struct dimm_drive_def_t* table, int size) {
    for (int i = 0; i < size; i++) {
        TTimingComboBox* combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName(table[i].name));

        if (combo != nullptr && combo->IsChanged()) {
            unsigned int value = combo->GetSelection();
            value = (value << 4) | value;   // both nibbles

            for (int r = 0; r < table[i].regCount; r++) {
                unsigned int pciAddress = Utils::MakePciAddress(0, 0, table[i].fn, table[i].regs[r]);
                unsigned int regValue = Utils::ReadPciReg(pciAddress);

                for (int o = 0; o < table[i].offsetCount; o++) {
                    regValue = Utils::SetBits(regValue, table[i].offsets[o], 8, value);
                }
                Utils::WritePciReg(pciAddress, regValue);
            }
        }
    }
}

void Registers::WriteBurstMode(const struct timing_def_t* table, int size) {
    string name = "BurstMode";
    timing_def_t def;
    unsigned int pciAddress, regValue, value;
    TTimingComboBox* combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName(name));

    if (combo != nullptr && combo != 0 && combo->IsChanged()) {
        def = Utils::GetDefByName(table, size, name);
        value = combo->GetSelection();

        // Write values for DIMM_0, DIMM_B1 and DIMM_A0
        for (int i = 0; i < 3; i++) {
            pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg + i * 8);
            regValue = Utils::ReadPciReg(pciAddress) & NF2_DRAM_CFG1_ACCESS_MASK;
            regValue = Utils::SetBits(regValue, def.offset, def.bits, value);
            Utils::WritePciReg(pciAddress, regValue);
        }
    }
}

void Registers::WriteDriveStrengthMode(const struct timing_def_t* table, int size) {
    string name = "DriveStrengthMode";
    timing_def_t def;
    unsigned int pciAddress, regValue, value;
    TTimingComboBox* combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName(name));

    if (combo != nullptr && combo != 0 && combo->IsChanged()) {
        def = Utils::GetDefByName(table, size, name);
        value = combo->GetSelection();

        // Write values for DIMM_0, DIMM_B1 and DIMM_A0
        for (int i = 0; i < 3; i++) {
            pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg + i * 8);
            regValue = (Utils::ReadPciReg(pciAddress) & NF2_DRAM_CFG2_ACCESS_MASK) | LBIT(21);
            regValue = Utils::SetBits(regValue, def.offset, def.bits, value);
            Utils::WritePciReg(pciAddress, regValue);
        }
    }
}

void Registers::WriteBusDisconnect() {
    unsigned int pciAddress = Utils::MakePciAddress(0, 0, 0, 0x6C);
    unsigned int regValue, value;
    TTimingComboBox* combo;

    combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName("STPGNTDisconnect"));

    if (combo != nullptr && combo != 0 && combo->IsChanged()) {
        regValue = Utils::ReadPciReg(pciAddress);
        value = combo->GetSelection();

        regValue = Utils::SetBits(regValue, 28, 1, ~value & 0x1);
        regValue = Utils::SetBits(regValue, 31, 1, value);
        Utils::WritePciReg(pciAddress, regValue);
    }

    combo = static_cast<TTimingComboBox *>(wxFrame::FindWindowByName("HALTDisconnect"));

    if (combo != nullptr && combo != 0 && combo->IsChanged()) {
        regValue = Utils::ReadPciReg(pciAddress);
        value = combo->GetSelection();

        regValue = Utils::SetBits(regValue, 14, 2, (value << 1) | value);
        Utils::WritePciReg(pciAddress, regValue);
    }
}

void Registers::WriteRomsipValues(const struct timing_def_t* table, int size) {
    timing_def_t def;
    unsigned int pciAddress, regValue, value;
    TAdvancedEdit* box;
    string name;

    for (int i = 0; i < size; i++) {
        name = table[i].name;
        box = static_cast<TAdvancedEdit *>(wxFrame::FindWindowByName(name));

        if (box != nullptr && box != 0 && box->isChanged) {
            def = Utils::GetDefByName(table, size, name);
            pciAddress = Utils::MakePciAddress(def.bus, def.device, def.fn, def.reg);
            regValue = Utils::ReadPciReg(pciAddress);

            unsigned long ulongValue;
            const wxString text = box->GetValue();
            if (text.empty() || text.length() > 2 || text.find_first_not_of("0123456789ABCDEFabcdef") != wxString::npos ||
                !text.ToULong(&ulongValue, 16)) continue;
            value = static_cast<unsigned int>(ulongValue);

            regValue = Utils::SetBits(regValue, def.offset, def.bits, value);
            Utils::WritePciReg(pciAddress, regValue);
        }
    }
}
