#ifndef FIDCHGDRIVER_H
#define FIDCHGDRIVER_H

#include <string>
#include "../include/FidChg.h"

#define FIDCHG_SERVICE_NAME "Nf2TwkrFidChg"

// Loads fidchg.sys as a kernel service while it is in use and removes the service on Close
class FidChgDriver {
public:
    FidChgDriver();
    ~FidChgDriver();

    static bool FileExists(const std::string& path);

    // On failure nothing stays installed and Error() has the reason
    bool Open(const std::string& path);
    void Close();
    bool IsOpen() const;
    const std::string& Error() const;

    bool ReadStatus(FidChg::Status& status);
    bool SetFid(int fid, DWORD sgtc, FidChg::SetReply& reply);

private:
    FidChgDriver(const FidChgDriver&);
    FidChgDriver& operator=(const FidChgDriver&);

    bool OpenDevice();
    bool StartDriver(const std::string& path);
    bool Fail(const char* step, DWORD code);
    static void RemoveService(SC_HANDLE service);

    HANDLE device;
    SC_HANDLE manager;
    SC_HANDLE service;
    std::string error;
};

#endif // FIDCHGDRIVER_H
