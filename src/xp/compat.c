#include "../renderer.h"

void API engineChooseResolution(void);
static BOOL limitPageFile;

/* Run before the retail runtime creates any worker or audio threads. */
static void single_processor(void)
{
    typedef BOOL (WINAPI *ReadMask)(HANDLE, PDWORD_PTR, PDWORD_PTR);
    typedef BOOL (WINAPI *WriteMask)(HANDLE, DWORD_PTR);
    HMODULE kernel = GetModuleHandleA("KERNEL32.DLL");
    if (!kernel) return;
    ReadMask query = (ReadMask)GetProcAddress(kernel, "GetProcessAffinityMask");
    WriteMask apply = (WriteMask)GetProcAddress(kernel, "SetProcessAffinityMask");
    if (!query || !apply) return;
    HANDLE process = GetCurrentProcess();
    DWORD_PTR allowed, system;
    if (!query(process, &allowed, &system)) return;
    allowed &= system;
    if (allowed && (allowed & (allowed-1)))
        apply(process, allowed & (0u-allowed));
}

void API engineXPStartup(void)
{
    /* Skip both workarounds on the Windows 9x family. */
    if (!(GetVersion() & 0x80000000u)) {
        limitPageFile = TRUE;
        single_processor();
    }
    engineChooseResolution();
}

/* The startup test adds dwAvailPhys and dwAvailPageFile as DWORDs.
   Keep the legacy 400 MiB ceiling, but never inflate available memory. */
void API engineXPMemory(LPMEMORYSTATUS status)
{
    GlobalMemoryStatus(status);
    if (!limitPageFile) return;
    const DWORD ceiling = 400u * 1024u * 1024u;
    if (status->dwTotalPageFile > ceiling) status->dwTotalPageFile = ceiling;
    if (status->dwAvailPageFile > status->dwTotalPageFile)
        status->dwAvailPageFile = status->dwTotalPageFile;
    if (status->dwAvailPageFile > 0xffffffffu - status->dwAvailPhys)
        status->dwAvailPageFile = 0xffffffffu - status->dwAvailPhys;
}
