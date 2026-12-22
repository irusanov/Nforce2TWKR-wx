#include "PciClock.h"
#include "ChipsetPanel.h"
#include "ClockEstimate.h"
#include "../../utils/Nforce2Pll.h"
#include <wx/bmpbuttn.h>
#include <wx/image.h>
#include <wx/settings.h>
#include <cmath>

// Solid triangle bitmap in the given colour, transparent elsewhere.
static wxBitmap MakeArrowBitmap(bool pointLeft, const wxColour& colour) {
    const int w = 6;
    const int h = 11;
    wxImage image(w, h);
    image.InitAlpha();

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            // distance from the tip: 0 at the tip, w - 1 at the flat side
            int d = pointLeft ? x : (w - 1 - x);
            double half = d * (h / 2.0) / (w - 1);
            bool inside = fabs((y + 0.5) - h / 2.0) <= half + 0.5;

            image.SetRGB(x, y, colour.Red(), colour.Green(), colour.Blue());
            image.SetAlpha(x, y, inside ? 255 : 0);
        }
    }

    return wxBitmap(image);
}

static wxButton* CreateArrowButton(wxWindow* parent, bool pointLeft) {
    wxBitmapButton* button = new wxBitmapButton(parent, wxID_ANY,
        MakeArrowBitmap(pointLeft, wxSystemSettings::GetColour(wxSYS_COLOUR_BTNTEXT)),
        wxDefaultPosition, wxSize(18, 18));
    button->SetBitmapDisabled(MakeArrowBitmap(pointLeft, wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)));
    return button;
}

ChipsetPanel::ChipsetPanel(wxWindow* parent, Cpu* cpu)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL, wxPanelNameStr),
      cpuReference(cpu), targetFsb(0), refreshedFsb(0), refreshedPci(0) {
    AddControls();
    RefreshData();
}

void ChipsetPanel::AddControls() {
    // Create the main sizer
    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer* rowSizer = new wxBoxSizer(wxHORIZONTAL);

    wxArrayString booleanChoicesArray = Utils::ConvertToWxArrayString(booleanChoices);
    wxArrayString latencyChoicesArray = Utils::ConvertToWxArrayString(latencyChoices);

    // "General"
    wxStaticBoxSizer* generalGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("General"));
    //wxStaticBox* staticBoxGeneral = generalGroupSizer->GetStaticBox();
    rowSizer->Add(generalGroupSizer, 1, wxEXPAND);
    wxFlexGridSizer* gridSizerGeneral = new wxFlexGridSizer(8, 2, 2, 0);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("CPU Disconnect")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("CPUDisconnect"), "", wxSize(76, 21), 0, 1, true, booleanChoicesArray), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("HALT State")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("HALTDisconnect"), "", wxSize(76, 21), 0, 1, true, booleanChoicesArray), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("STPGNT State")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("STPGNTDisconnect"), "", wxSize(76, 21), 0, 1, true, Utils::ConvertToWxArrayString(booleanChoicesReversed)), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("AGP Fast Write")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("AGPFastWrite"), "", wxSize(76, 21), 0, 1, true, booleanChoicesArray), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("AGP SBA")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("AGPSBA"), "", wxSize(76, 21), 0, 1, true, booleanChoicesArray), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("AGP Ctrl Latency")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("AGPControllerLatency"), "", wxSize(76, 21), 0, 1, true, latencyChoicesArray, true), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("AGP Bus Latency")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("AGPBusLatency"), "", wxSize(76, 21), 0, 1, true, latencyChoicesArray, true), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerGeneral->Add(new wxStaticText(this, wxID_ANY, _("PCI Latency Timer")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerGeneral->Add(new TTimingComboBox(this, _T("PCILatencyTimer"), "", wxSize(76, 21), 0, 1, true, Utils::ConvertToWxArrayString(pciLatencyChoices), true), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    generalGroupSizer->Add(gridSizerGeneral, 1, wxEXPAND | wxBOTTOM, 5);

    // "S2K"
    wxStaticBoxSizer* s2kGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("S2K"));
    //wxStaticBox* staticBoxS2k = s2kGroupSizer->GetStaticBox();
    rowSizer->Add(s2kGroupSizer, 1, wxEXPAND | wxLEFT, 5);

    wxFlexGridSizer* gridSizerS2k = new wxFlexGridSizer(8, 2, 2, 0);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("WRCOUNT")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("XCAARB_WRCOUNT"), "", wxSize(48, 21), 0, 7), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("RDCOUNT")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("XCAARB_RDCOUNT"), "", wxSize(48, 21), 0, 7), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("PRCOUNT")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("XCAARB_PRCOUNT"), "", wxSize(48, 21), 0, 7), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    // S2K delays are read-only (display only), same as in the VCL version.
    // WRTORD/RDTOWR register values are 0-based, labels are the actual delay (value + 1).
    wxArrayString wrtordChoices;
    wrtordChoices.Add("1");
    wrtordChoices.Add("2");

    wxArrayString rdtowrChoices;
    rdtowrChoices.Add("1");
    rdtowrChoices.Add("2");
    rdtowrChoices.Add("3");
    rdtowrChoices.Add("4");

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("WRDATA Delay")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("WRDATA_Delay"), "", wxSize(48, 21), 0, 7, false), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("WRTORD Delay")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("WRTORD_Delay"), "", wxSize(48, 21), 0, 1, false, wrtordChoices), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("RDTOWR Delay")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("RDTOWR_Delay"), "", wxSize(48, 21), 0, 3, false, rdtowrChoices), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("SYSDCOUT Delay")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("SYSDCOUT_Delay"), "", wxSize(48, 21), 0, 3, false), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    gridSizerS2k->Add(new wxStaticText(this, wxID_ANY, _("SYSDCIN Delay")), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 5);
    gridSizerS2k->Add(new TTimingComboBox(this, _T("SYSDCIN_Delay"), "", wxSize(48, 21), 0, 15, false), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);

    s2kGroupSizer->Add(gridSizerS2k, 1, wxEXPAND | wxBOTTOM, 5);

    // "FSB"
    wxStaticBoxSizer* fsbGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("FSB"));
    //wxStaticBox* staticBoxFsb = fsbGroupSizer->GetStaticBox();

    wxBoxSizer* s1 = new wxBoxSizer(wxHORIZONTAL);
    pllSlider = new wxSlider(this, wxID_ANY, -1, NFORCE2_MIN_FSB, NFORCE2_MAX_FSB);
    pllSliderValue = new TReadonlyTextBox(this, wxEmptyString, 84, _T("PllSliderValue"));

    // The arrows are drawn bitmaps, not Webdings glyphs: that font is not always usable
    // (the ANSI build maps it to the system code page, so on non-English systems the
    // buttons showed plain "3" and "4")
    buttonPllPrev = CreateArrowButton(this, true);
    buttonPllNext = CreateArrowButton(this, false);

    s1->Add(pllSlider, 1, wxEXPAND | wxALL, 0);
    s1->Add(buttonPllPrev, 0);
    s1->Add(buttonPllNext, 0, wxLEFT, 2);
    s1->Add(pllSliderValue, 0, wxLEFT, 10);

    fsbGroupSizer->Add(s1, 1, wxEXPAND | wxALIGN_CENTRE_VERTICAL | wxALL, 5);

    // "AGP"
    wxStaticBoxSizer* agpGroupSizer = new wxStaticBoxSizer(wxVERTICAL, this, _("AGP / PCI"));
    //wxStaticBox* staticBoxAgp = agpGroupSizer->GetStaticBox();

    wxBoxSizer* s2 = new wxBoxSizer(wxHORIZONTAL);
    pciSlider = new wxSlider(this, wxID_ANY, -1, 36, 200);
    pciSliderValue = new TReadonlyTextBox(this, wxEmptyString, 84, _T("PciSliderValue"));

    buttonPciPrev = CreateArrowButton(this, true);
    buttonPciNext = CreateArrowButton(this, false);

    s2->Add(pciSlider, 1, wxEXPAND | wxALL, 0);
    s2->Add(buttonPciPrev, 0);
    s2->Add(buttonPciNext, 0, wxLEFT, 2);
    s2->Add(pciSliderValue, 0, wxLEFT, 10);

    agpGroupSizer->Add(s2, 1, wxEXPAND | wxALIGN_CENTRE_VERTICAL | wxALL, 5);

    // Add child sizers
    mainSizer->Add(rowSizer, 0, wxEXPAND | wxALL, 5);
    mainSizer->Add(fsbGroupSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);
    mainSizer->Add(agpGroupSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);

    // Set the main sizer for the frame
    SetSizerAndFit(mainSizer);

    pciSlider->Bind(wxEVT_SCROLL_THUMBTRACK, &ChipsetPanel::OnPciSliderChange, this);
    pciSlider->Bind(wxEVT_SCROLL_CHANGED, &ChipsetPanel::OnPciSliderChange, this);
    pllSlider->Bind(wxEVT_SCROLL_THUMBTRACK, &ChipsetPanel::OnPllSliderChange, this);
    pllSlider->Bind(wxEVT_SCROLL_CHANGED, &ChipsetPanel::OnPllSliderChange, this);
    buttonPciNext->Bind(wxEVT_BUTTON, &ChipsetPanel::OnButtonPciNextClick, this);
    buttonPciPrev->Bind(wxEVT_BUTTON, &ChipsetPanel::OnButtonPciPrevClick, this);
    buttonPllNext->Bind(wxEVT_BUTTON, &ChipsetPanel::OnButtonPllNextClick, this);
    buttonPllPrev->Bind(wxEVT_BUTTON, &ChipsetPanel::OnButtonPllPrevClick, this);
}

void ChipsetPanel::UpdatePciSlider(unsigned int mul, unsigned int div) {
    const unsigned position = PciClock::Position(mul, div);
    if (!position || position > 255) {
        pciSlider->Disable();
        buttonPciPrev->Disable();
        buttonPciNext->Disable();
        pciSliderValue->SetValue("N/A");
        return;
    }
    pciSlider->Enable();
    double pci = (mul * 6.25) / div;
    mul = position;
    double agp = pci * 2.0;

    if (mul < static_cast<unsigned int>(pciSlider->GetMin())) {
        pciSlider->SetMin(mul);
    } else if (mul > static_cast<unsigned int>(pciSlider->GetMax())) {
        pciSlider->SetMax(mul);
    }

    pciSlider->SetValue(mul);
    pciSliderValue->SetValue(wxString::Format("%.2f / %.2f", agp, pci));

    int sliderValue = pciSlider->GetValue();
    bool minReached = sliderValue <= pciSlider->GetMin();
    bool maxReached = sliderValue >= pciSlider->GetMax();

    buttonPciNext->Enable(!maxReached);
    buttonPciPrev->Enable(!minReached);
}

void ChipsetPanel::UpdatePllSlider(double fsb) {
    if (fsb > 0) {
        targetFsb = fsb;
        pllSlider->SetValue(static_cast<int>(fsb));
        pllSliderValue->SetValue(wxString::Format("%.2f MHz", targetFsb));

        bool minReached = ceil(fsb) <= pllSlider->GetMin();
        bool maxReached = floor(fsb) >= pllSlider->GetMax();

        buttonPllNext->Enable(!maxReached);
        buttonPllPrev->Enable(!minReached);
    }
}

void ChipsetPanel::RefreshData() {
    cpuReference->RefreshCpuSpeed();
    const cpu_info_t& info = cpuReference->GetCpuInfo();
    refreshedPci = PciClock::Position(info.pciMul, info.pciDiv);
    UpdatePciSlider(info.pciMul, info.pciDiv);
    refreshedFsb = targetFsb; // explicit Refresh or Apply discards the old target
    SyncFsb();
}

void ChipsetPanel::SyncFsb() {
    // Tab switches must not discard an unapplied user selection.
    if (targetFsb != refreshedFsb) return;
    const cpu_info_t& cpuInfo = cpuReference->GetCpuInfo();
    refreshedFsb = ClockEstimate::Slider(cpuInfo.fsb, cpuInfo.fsbFromPll, cpuInfo.pllActive,
                                         Nforce2Pll::TableFsb(cpuInfo.fsbFromPll));
    wxString detail = wxString::Format(_("CPU %.2f MHz, multiplier %.1fx, calculated FSB %.2f MHz"),
                                       cpuInfo.frequency, cpuInfo.multi, cpuInfo.fsb);
    detail += wxString::Format(cpuInfo.pllActive ? _("\nRaw PLL %.2f MHz") : _("\nBoot clock %.2f MHz"),
                               cpuInfo.fsbFromPll);
    if (cpuInfo.fid < 16) detail += wxString::Format(_(", chipset FID %Xh"), cpuInfo.fid);
    if (cpuInfo.usedHwcr)
        detail += wxString::Format(_("\nMultiplier from CPU HWCR %08Xh"), cpuInfo.hwcrLow);
    pllSliderValue->SetToolTip(detail);
    pllSlider->SetToolTip(detail);
    if (refreshedFsb > 0) UpdatePllSlider(refreshedFsb);
    else {
        targetFsb = 0;
        pllSliderValue->SetValue("N/A");
    }
}

// PCI/AGP
void ChipsetPanel::OnPciSliderChange(wxScrollEvent& event) {
    UpdatePciSlider(pciSlider->GetValue());
}

void ChipsetPanel::OnButtonPciPrevClick(wxCommandEvent& event) {
    UpdatePciSlider(pciSlider->GetValue() - 1);
}

void ChipsetPanel::OnButtonPciNextClick(wxCommandEvent& event){
    UpdatePciSlider(pciSlider->GetValue() + 1);
}

bool ChipsetPanel::ApplyPciClock() {
    return !pciSlider->IsEnabled() || PciClock::Apply(refreshedPci, pciSlider->GetValue());
}

// Pll
void ChipsetPanel::OnPllSliderChange(wxScrollEvent& event) {
    int position = pllSlider->GetValue();
    pair<double, int> p;

    if (position < static_cast<int>(targetFsb)) {
        p = cpuReference->GetPll().GetPrevPll(position);
    } else {
        p = cpuReference->GetPll().GetNextPll(position);
    }

    UpdatePllSlider(p.first);
}

void ChipsetPanel::OnButtonPllPrevClick(wxCommandEvent& event) {
    pair<double, int>prevPll = cpuReference->GetPll().GetPrevPll(targetFsb);
    double fsb = prevPll.first;

    if (fsb > 0) {
        UpdatePllSlider(fsb);
    }
}

void ChipsetPanel::OnButtonPllNextClick(wxCommandEvent& event){
    pair<double, int>nextPll = cpuReference->GetPll().GetNextPll(targetFsb);
    double fsb = nextPll.first;

    if (fsb > 0) {
        UpdatePllSlider(fsb);
    }
}

void ChipsetPanel::SetTargetFsb(double fsb) {
    UpdatePllSlider(fsb);
}

double ChipsetPanel::GetTargetFsb() {
    return targetFsb == refreshedFsb ? 0 : targetFsb;
}
