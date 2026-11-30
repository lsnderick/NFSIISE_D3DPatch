#include "renderer.h"

void *memcpy(void *dst, const void *src, size_t n)
{
    void *result = dst;
    __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
    return result;
}

void *memset(void *dst, int c, size_t n)
{
    void *result = dst;
    __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(c) : "memory");
    return result;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    while (n--) {
        if (*p != *q) return (int)*p - *q;
        ++p;
        ++q;
    }
    return 0;
}

void *alloc_bytes(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void free_bytes(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

/* The game tests a byte count on the working drive before opening its save files. */
BOOL API engineHasDiskSpace(DWORD required)
{
    typedef BOOL (WINAPI *FreeSpaceEx)(LPCSTR, PULARGE_INTEGER, PULARGE_INTEGER, PULARGE_INTEGER);
    HMODULE kernel = GetModuleHandleA("KERNEL32.DLL");
    FreeSpaceEx query = kernel ? (FreeSpaceEx)GetProcAddress(kernel, "GetDiskFreeSpaceExA") : NULL;
    ULARGE_INTEGER available;
    if (query && query(NULL, &available, NULL, NULL))
        return available.HighPart != 0 || available.LowPart >= required;

    /* First-release Windows 95 provides the cluster-based query. Round the
       request up to whole sectors so even the intermediate product fits. */
    DWORD sectorsPerCluster, bytesPerSector, freeClusters, totalClusters;
    if (!GetDiskFreeSpaceA(NULL, &sectorsPerCluster, &bytesPerSector, &freeClusters, &totalClusters)
        || !bytesPerSector || !sectorsPerCluster)
        return FALSE;
    DWORD neededSectors = required / bytesPerSector + (required % bytesPerSector != 0);
    return (ULONGLONG)freeClusters * sectorsPerCluster >= neededSectors;
}

float pow2f_x87(float x)
{
    float result;
    if (x < -126) return 0;
    if (x > 126) x = 126;
    __asm__ volatile("flds %1; fld %%st(0); frndint; fxch; fsub %%st(1); "
                     "f2xm1; fld1; faddp; fscale; fstp %%st(1); fstps %0"
                     : "=m"(result) : "m"(x) : "st", "st(1)", "st(2)");
    return result;
}

void diag(const char *operation, HRESULT result)
{
    static const char *seen[24];
    static unsigned count;
    for (unsigned i = 0; i < count; ++i) if (seen[i] == operation) return;
    if (count == sizeof(seen)/sizeof(*seen)) return;
    seen[count++] = operation;
    char line[160];
    int n = wsprintfA(line, "%s (0x%08lX)\r\n", operation, (DWORD)result);
    HANDLE file = CreateFileA("NFS2D3D.LOG", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                              count == 1 ? CREATE_ALWAYS : OPEN_ALWAYS, 0, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written;
        SetFilePointer(file, 0, NULL, FILE_END);
        WriteFile(file, line, n, &written, NULL);
        CloseHandle(file);
    }
}

LONG WINAPI engineExceptionFilter(EXCEPTION_POINTERS *fault)
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    if (fault && fault->ExceptionRecord) {
        EXCEPTION_RECORD *record = fault->ExceptionRecord;
        diag("Unhandled exception", record->ExceptionCode);
        diag("Fault address", (DWORD)(UINT_PTR)record->ExceptionAddress);
        diag("Executable base", (DWORD)(UINT_PTR)base);
    }
    /* Preserve the retail Watcom runtime's exception disposition. */
    LPTOP_LEVEL_EXCEPTION_FILTER retail = (LPTOP_LEVEL_EXCEPTION_FILTER)(base + 0xb69aa);
    return retail(fault);
}
