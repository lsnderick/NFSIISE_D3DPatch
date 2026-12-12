#include "renderer.h"

void *memcpy(void *dst, const void *src, size_t n)
{
    void *result = dst;
    size_t words=n/4;
    __asm__ volatile("rep movsl" : "+D"(dst), "+S"(src), "+c"(words) : : "memory");
    n&=3;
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
    /* Most framebuffer rows and blank tiles compare equal. Use unaligned
       x86 word loads, then find the first differing byte in memory order. */
    while (n>=4) {
        DWORD left, right;
        __builtin_memcpy(&left,p,4);
        __builtin_memcpy(&right,q,4);
        if (left!=right) break;
        p+=4;
        q+=4;
        n-=4;
    }
    while (n--) {
        if (*p != *q) return (int)*p - *q;
        ++p;
        ++q;
    }
    return 0;
}

void *alloc_bytes(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void *alloc_pixels(size_t size) { return HeapAlloc(GetProcessHeap(), 0, size); }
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
