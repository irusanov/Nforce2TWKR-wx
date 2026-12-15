#include "TweaksPanel.h"
#include "Constants.h"
#include "ols/OlsApiInitExt.h"
#include "../../utils/Utils.h"

#ifndef MSR_K7_SYSCFG
#define MSR_K7_SYSCFG 0xc0010010
#endif

// ---------------------------------------------------------------------------
// Supported checks
// ---------------------------------------------------------------------------

// SSE exists on Palomino (model 6) and newer K7 cores, model 6 - 10
static bool IsSseDisableSupported(const cpu_info_t& cpuInfo, unsigned long eax, unsigned long edx) {
    return cpuInfo.model >= 6 && cpuInfo.model <= 10;
}

// AMD tech note 27212: Thoroughbred-B (model 8 stepping 1) and newer.
// Only toggle bit 30 when CLK_CTL[31:20] is the known 0x200 or 0x600 value.
static bool IsClkCtlSupported(const cpu_info_t& cpuInfo, unsigned long eax, unsigned long edx) {
    bool model = (cpuInfo.model == 8 && cpuInfo.stepping >= 1) || cpuInfo.model > 8;
    return model && (eax & 0xBFF00000) == 0x20000000;
}

// ---------------------------------------------------------------------------
// Tweakable bits
//
// Only bits with a verified meaning on K7 are listed here. Add new entries
// to this table, the UI is generated from it.
// ---------------------------------------------------------------------------

static const msr_bit_def_t tweakDefs[] = {
    {
        MSR_K7_HWCR, 15,
        "Enable SSE (HWCR SSEDIS = 0)",
        "HWCR[15] SSEDIS. Some BIOSes leave SSE disabled on Palomino, Morgan, Thoroughbred and Barton.\n"
        "Programs detect SSE when they start, restart them after changing this.\n"
        "Don't disable SSE while programs that use it are running.",
        true,
        IsSseDisableSupported
    },
    {
        MSR_K7_CLK_CTL, 30,
        "CLK_CTL 0x200xxxxx (AMD TN 27212)",
        "CLK_CTL[31:20] = 0x200 instead of 0x600.\n"
        "AMD tech note 27212: Thoroughbred-B and newer are more robust with this value,\n"
        "Linux sets it automatically. Mostly relevant with CPU/halt disconnect enabled.",
        true,
        IsClkCtlSupported
    },
};

// Registers shown as raw values
static const msr_reg_def_t registerDefs[] = {
    { MSR_K7_HWCR,           "HWCR"           },
    { MSR_K7_SYSCFG,         "SYSCFG"         },
    { MSR_K7_CLK_CTL,        "CLK_CTL"        },
    { MSR_K7_MANID,          "MANID"          },
    { MSR_K7_FID_VID_CTL,    "FID_VID_CTL"    },
    { MSR_K7_FID_VID_STATUS, "FID_VID_STATUS" },
};

// ---------------------------------------------------------------------------

TweaksPanel::TweaksPanel(wxWindow* parent, Cpu* cpu)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL, wxPanelNameStr),
      cpuReference(cpu),
      isK7(false),
      savedVcoreSelection(wxNOT_FOUND),
      textVoltageStatus(NULL),
      choiceVcore(NULL),
      textCpuVid(NULL),
      textFidVidStatus(NULL) {

    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    isK7 = cpuInfo.isAmd && cpuInfo.family == 6;

    // The ATXP1 is only looked for on K7 systems (it lives on the nForce2 SMBus)
    if (isK7) {
        atxp1.Detect();
    }

    AddControls();
    RefreshData();
}

bool TweaksPanel::ReadMsr(unsigned int msr, unsigned long& eax, unsigned long& edx) {
    eax = 0;
    edx = 0;
    return Rdmsr(msr, &eax, &edx) != 0;
}

bool TweaksPanel::GetBit(unsigned long eax, unsigned long edx, int bit) {
    if (bit < 32) {
        return Utils::GetBits(eax, bit, 1) == 1;
    }

    return Utils::GetBits(edx, bit - 32, 1) == 1;
}

void TweaksPanel::AddVoltageControls(wxSizer* mainSizer) {
    wxStaticBoxSizer* groupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("CPU Voltage"));

    if (atxp1.IsPresent()) {
        textVoltageStatus = new wxStaticText(this, wxID_ANY,
                                             wxString::Format(_("ATXP1 voltage controller (SMBus %04X, address %02X)"),
                                                     atxp1.GetSmbusBase(), atxp1.GetAddress()));
    } else {
        textVoltageStatus = new wxStaticText(this, wxID_ANY, _("No ATXP1 voltage controller found, Vcore control is not available."));
    }
    groupSizer->Add(textVoltageStatus, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    // VCore selection: first item restores the CPU VID, then 1.850 V - 1.100 V
    wxArrayString vcoreChoices;
    vcoreChoices.Add(_("CPU VID (default)"));
    for (int vid = 0; vid <= ATXP1_MAX_VID; vid++) {
        vcoreChoices.Add(wxString::Format("%.3f V", Atxp1::VidToMillivolts(vid) / 1000.0));
    }

    wxFlexGridSizer* grid = new wxFlexGridSizer(2, 4, TWEAKS_PANEL_ROW_SPACING, 5);
    grid->AddGrowableCol(1, 1);

    choiceVcore = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxSize(120, -1), vcoreChoices);
    choiceVcore->SetToolTip(_("Vcore through the ATXP1 voltage controller, changed in 25 mV steps.\n"
                              "The override may stay active after a reboot or standby on some boards,\n"
                              "set CPU VID (default) before shutting down if you undervolt."));
    choiceVcore->Bind(wxEVT_CHOICE, &TweaksPanel::OnVcoreChange, this);
    textCpuVid = new TReadonlyTextBox(this, wxEmptyString, 80);
    textFidVidStatus = new TReadonlyTextBox(this, wxEmptyString, 120);
    textFidVidStatus->SetToolTip(_("Current multiplier and VID from MSR FID_VID_STATUS (read only).\n"
                                   "On-the-fly multiplier changes are not supported on nForce2."));

    grid->Add(new wxStaticText(this, wxID_ANY, _("VCore")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(choiceVcore, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(new wxStaticText(this, wxID_ANY, _("CPU VID")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(textCpuVid, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);

    grid->Add(new wxStaticText(this, wxID_ANY, _("FID/VID")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
    grid->Add(textFidVidStatus, 0, wxALIGN_CENTER_VERTICAL);
    grid->AddSpacer(0);
    grid->AddSpacer(0);

    groupSizer->Add(grid, 0, wxEXPAND | wxBOTTOM, 5);
    mainSizer->Add(groupSizer, 0, wxEXPAND | wxALL, 5);
}

void TweaksPanel::RefreshVoltage() {
    // FID/VID status from the CPU (read only)
    unsigned long eax, edx;

    if (isK7 && ReadMsr(MSR_K7_FID_VID_STATUS, eax, edx)) {
        int cfid = eax & 0x1f;
        int cvid = edx & 0x1f;
        textFidVidStatus->SetValue(wxString::Format("x%.1f / %.3f V", fid_codes[cfid] / 10.0, Atxp1::VidToMillivolts(cvid) / 1000.0));
    } else {
        textFidVidStatus->SetValue("N/A");
    }

    if (!atxp1.IsPresent()) {
        choiceVcore->Enable(false);
        textCpuVid->SetValue("N/A");
        savedVcoreSelection = wxNOT_FOUND;
        return;
    }

    int cpuVid = atxp1.ReadCpuVid();
    bool overrideEnabled = false;
    int currentVid = atxp1.ReadCurrentVid(&overrideEnabled);

    textCpuVid->SetValue(cpuVid != ATXP1_NO_VID ? wxString::Format("%.3f V", Atxp1::VidToMillivolts(cpuVid) / 1000.0) : wxString("N/A"));

    if (currentVid == ATXP1_NO_VID) {
        savedVcoreSelection = wxNOT_FOUND;
    } else if (!overrideEnabled) {
        savedVcoreSelection = 0;
    } else {
        savedVcoreSelection = currentVid <= ATXP1_MAX_VID ? currentVid + 1 : wxNOT_FOUND;
    }

    choiceVcore->SetSelection(savedVcoreSelection);
    choiceVcore->Enable(currentVid != ATXP1_NO_VID);
    SetChangedFont(choiceVcore, false);
}

bool TweaksPanel::ApplyVoltage() {
    if (!atxp1.IsPresent() || !choiceVcore->IsEnabled()) {
        return true;
    }

    int selection = choiceVcore->GetSelection();

    if (selection == wxNOT_FOUND || selection == savedVcoreSelection) {
        return true;
    }

    if (selection == 0) {
        return atxp1.RestoreCpuVid();
    }

    int vid = selection - 1;
    int cpuVid = atxp1.ReadCpuVid();

    // Ask before going above the CPU default voltage (lower VID = higher voltage)
    if (cpuVid != ATXP1_NO_VID && vid < cpuVid) {
        wxString msg = wxString::Format(_("Set Vcore to %.3f V, above the CPU default of %.3f V?"),
                                        Atxp1::VidToMillivolts(vid) / 1000.0, Atxp1::VidToMillivolts(cpuVid) / 1000.0);

        if (wxMessageBox(msg, _("Confirmation"), wxYES_NO | wxICON_WARNING, this) != wxYES) {
            return true;
        }
    }

    return atxp1.SetVid(vid);
}

void TweaksPanel::OnVcoreChange(wxCommandEvent& event) {
    bool changed = choiceVcore->GetSelection() != savedVcoreSelection;
    SetChangedFont(choiceVcore, changed);
}

void TweaksPanel::AddControls() {
    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

    AddVoltageControls(mainSizer);

    // Tweaks
    wxStaticBoxSizer* tweaksGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("K7 MSR Tweaks"));

    for (size_t i = 0; i < COUNT_OF(tweakDefs); i++) {
        tweak_control_t tweak;
        tweak.def = &tweakDefs[i];
        tweak.savedState = false;
        tweak.supported = false;
        tweak.checkBox = new wxCheckBox(this, wxID_ANY, tweakDefs[i].label);
        tweak.checkBox->SetToolTip(wxString::Format("MSR %08X bit %d\n%s", tweakDefs[i].msr, tweakDefs[i].bit, tweakDefs[i].tooltip));
        tweak.checkBox->Bind(wxEVT_CHECKBOX, &TweaksPanel::OnCheckBoxClick, this);

        tweaksGroupSizer->Add(tweak.checkBox, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);
        tweaks.push_back(tweak);
    }

    wxStaticText* note = new wxStaticText(this, wxID_ANY,
                                          isK7 ? _("Changes are written with Apply and are lost after a reboot.")
                                               : _("Not a K7 CPU, MSR tweaks are disabled."));
    tweaksGroupSizer->Add(note, 0, wxEXPAND | wxALL, TWEAKS_PANEL_ROW_SPACING + 1);

    mainSizer->Add(tweaksGroupSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);

    // Raw MSR values
    wxStaticBoxSizer* registersGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("MSR Values (EDX:EAX)"));
    wxFlexGridSizer* grid = new wxFlexGridSizer(COUNT_OF(registerDefs), 3, TWEAKS_PANEL_ROW_SPACING, 5);
    grid->AddGrowableCol(2, 1);

    for (size_t i = 0; i < COUNT_OF(registerDefs); i++) {
        grid->Add(new wxStaticText(this, wxID_ANY, registerDefs[i].name), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5);
        grid->Add(new wxStaticText(this, wxID_ANY, wxString::Format("%08X", registerDefs[i].msr)), 0, wxALIGN_CENTER_VERTICAL);

        TReadonlyTextBox* box = new TReadonlyTextBox(this, wxEmptyString, 130);
        grid->Add(box, 0, wxALIGN_RIGHT | wxRIGHT, 5);
        registerBoxes.push_back(box);
    }

    registersGroupSizer->Add(grid, 0, wxEXPAND | wxBOTTOM, 5);
    mainSizer->Add(registersGroupSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);

    SetSizerAndFit(mainSizer);

}

void TweaksPanel::RefreshData() {
    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    unsigned long eax, edx;

    RefreshVoltage();

    // Tweaks
    for (size_t i = 0; i < tweaks.size(); i++) {
        tweak_control_t& tweak = tweaks[i];
        bool readOk = ReadMsr(tweak.def->msr, eax, edx);

        tweak.supported = isK7 && readOk && tweak.def->isSupported(cpuInfo, eax, edx);

        bool bit = readOk ? GetBit(eax, edx, tweak.def->bit) : false;
        tweak.savedState = tweak.def->inverted ? !bit : bit;

        tweak.checkBox->SetValue(readOk ? tweak.savedState : false);
        tweak.checkBox->Enable(tweak.supported);
        UpdateHighlight(tweak);
    }

    // Raw values
    for (size_t i = 0; i < registerBoxes.size(); i++) {
        if (ReadMsr(registerDefs[i].msr, eax, edx)) {
            registerBoxes[i]->SetValue(wxString::Format("%08lX:%08lX", edx, eax));
        } else {
            registerBoxes[i]->SetValue("N/A");
        }
    }
}

bool TweaksPanel::Apply() {
    bool result = true;
    unsigned long eax, edx;

    if (!ApplyVoltage()) {
        result = false;
    }

    for (size_t i = 0; i < tweaks.size(); i++) {
        tweak_control_t& tweak = tweaks[i];
        bool checked = tweak.checkBox->GetValue();

        if (!tweak.supported || checked == tweak.savedState) {
            continue;
        }

        // Read-modify-write, only the selected bit is changed
        if (!ReadMsr(tweak.def->msr, eax, edx)) {
            result = false;
            continue;
        }

        unsigned int bitValue = (tweak.def->inverted ? !checked : checked) ? 1 : 0;

        if (tweak.def->bit < 32) {
            eax = Utils::SetBits(eax, tweak.def->bit, 1, bitValue);
        } else {
            edx = Utils::SetBits(edx, tweak.def->bit - 32, 1, bitValue);
        }

        if (Wrmsr(tweak.def->msr, eax, edx) == 0) {
            result = false;
        }
    }

    RefreshData();

    if (!result) {
        wxMessageBox(_("Could not apply one or more values."), _("Error"), wxOK | wxICON_ERROR, this);
    }

    return result;
}

void TweaksPanel::UpdateHighlight(tweak_control_t& tweak) {
    bool changed = tweak.supported && tweak.checkBox->GetValue() != tweak.savedState;
    SetChangedFont(tweak.checkBox, changed);
}

// Changed values are shown in bold (custom background colours on native
// controls caused a crash on exit with wxWidgets 3.0)
void TweaksPanel::SetChangedFont(wxWindow* window, bool changed) {
    wxFont font = GetFont();
    font.SetWeight(changed ? wxFONTWEIGHT_BOLD : wxFONTWEIGHT_NORMAL);
    window->SetFont(font);
}

void TweaksPanel::OnCheckBoxClick(wxCommandEvent& event) {
    for (size_t i = 0; i < tweaks.size(); i++) {
        if (tweaks[i].checkBox == event.GetEventObject()) {
            UpdateHighlight(tweaks[i]);
            break;
        }
    }
}
