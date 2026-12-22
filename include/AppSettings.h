#ifndef APPSETTINGS_H
#define APPSETTINGS_H

#include <wx/string.h>
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include "FidMethod.h"

class AppSettings {
private:
    wxString ExeName;
    wxString FileName;
    wxString Path;

public:
    // General options
    bool MinimizeToTray;
    bool MinimizeHintShown;
    bool SaveWindowPosition;
    int WindowTop;
    int WindowLeft;
    int MultiplierMethod;       // FidMethod

    // Auto-validation Bot options
    wxString CpuzPath;
    int Sleep;
    int Step;
    bool Ultra;
    bool Reverse;

    AppSettings();

    // Load settings.ini
    void Load();

    // Save settings.ini
    void Save();

    void Reset();
};

#endif // APPSETTINGS_H
