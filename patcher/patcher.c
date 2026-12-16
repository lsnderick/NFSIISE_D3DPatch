#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include "payload.h"

static const char title[] = "NFS II SE Direct3D Patcher";
static const char missing[] = "Choose the game folder containing the original NFS2SEA.EXE.";
static const char unsupported[] = "This NFS2SEA.EXE is not a supported original. Use the English/Spanish USA release or USA rerelease.";
static const char outputConflict[] = "A different NFS2SED3D.EXE already exists. Rename it and click Generate again.";
static const char writeError[] = "Could not create NFS2SED3D.EXE. Check the folder permissions and free disk space.";
static const char iniError[] = "NFS2SED3D.EXE is ready, but the config file could not be created. Check folder permissions and click Generate again.";

void __cdecl checksum(const BYTE *data, DWORD length, BYTE digest[32]);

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

typedef struct {
    HANDLE file;
    HANDLE mapping;
    const BYTE *data;
} Image;

static void close_image(Image *image)
{
    if (image->data) UnmapViewOfFile(image->data);
    if (image->mapping) CloseHandle(image->mapping);
    if (image->file != INVALID_HANDLE_VALUE) CloseHandle(image->file);
}

static BOOL verify(Image *image, const char *path, DWORD size, const BYTE *expected)
{
    DWORD high = 0;
    BYTE digest[32];
    image->file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (image->file == INVALID_HANDLE_VALUE || GetFileSize(image->file, &high) != size || high) return FALSE;
    image->mapping = CreateFileMappingA(image->file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!image->mapping) return FALSE;
    image->data = MapViewOfFile(image->mapping, FILE_MAP_READ, 0, 0, size);
    if (!image->data) return FALSE;
    checksum(image->data, size, digest);
    for (unsigned i=0; i<sizeof(digest); ++i)
        if (digest[i] != expected[i]) return FALSE;
    return TRUE;
}

typedef struct {
    const BYTE *commands;
    DWORD length, size;
    const BYTE *hash;
} Variant;

static const Variant normal = {operations, sizeof(operations), TARGET_SIZE, targetHash};
static const Variant xp = {xpOperations, sizeof(xpOperations), XP_TARGET_SIZE, xpTargetHash};

static BOOL matches_target(const char *path, const Variant *variant)
{
    Image image = {INVALID_HANDLE_VALUE, NULL, NULL};
    BOOL ok = verify(&image, path, variant->size, variant->hash);
    close_image(&image);
    return ok;
}

static void join(char *path, const char *folder, const char *name)
{
    lstrcpyA(path, folder);
    if (path[lstrlenA(path)-1] != '\\') lstrcatA(path, "\\");
    lstrcatA(path, name);
}

static BOOL write_all(HANDLE file, const BYTE *bytes, DWORD count)
{
    DWORD written;
    return WriteFile(file, bytes, count, &written, NULL) && written == count;
}

static DWORD read32(const BYTE *p)
{
    return (DWORD)p[0] | ((DWORD)p[1]<<8) | ((DWORD)p[2]<<16) | ((DWORD)p[3]<<24);
}

/* Buffer the many short changes into sequential disk writes. The input is
   read-only and paged by Windows. No second game-sized heap buffer is needed. */
static BOOL generate(HANDLE file, const BYTE *original, const Variant *variant)
{
    static BYTE buffer[16384];
    const BYTE *p = variant->commands, *end = p + variant->length;
    DWORD used = 0, total = 0;
    while (p != end) {
        if (end-p < 5) return FALSE;
        BYTE kind = *p++, fill = 0;
        DWORD length = read32(p);
        const BYTE *bytes = NULL;
        p += 4;
        if (!length || length > variant->size-total) return FALSE;
        total += length;
        switch (kind) {
        case 'C': {
            if (end-p < 4) return FALSE;
            DWORD offset = read32(p);
            p += 4;
            if (offset > SOURCE_SIZE || length > SOURCE_SIZE-offset) return FALSE;
            bytes = original+offset;
            break;
        }
        case 'L':
            if (length > (DWORD)(end-p)) return FALSE;
            bytes = p;
            p += length;
            break;
        case 'F':
            if (p == end) return FALSE;
            fill = *p++;
            break;
        default: return FALSE;
        }
        while (length) {
            DWORD n = sizeof(buffer)-used;
            if (n > length) n = length;
            if (bytes) {
                memcpy(buffer+used, bytes, n);
                bytes += n;
            } else {
                memset(buffer+used, fill, n);
            }
            length -= n;
            used += n;
            if (used == sizeof(buffer)) {
                if (!write_all(file, buffer, used)) return FALSE;
                used = 0;
            }
        }
    }
    return total == variant->size && (!used || write_all(file,buffer,used));
}

static BOOL regular_file(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL ensure_ini(const char *folder)
{
    char path[MAX_PATH], temp[MAX_PATH];
    join(path, folder, "NFS2SED3D.INI");
    if (regular_file(path)) return TRUE;
    if (!GetTempFileNameA(folder, "nfs", 0, temp)) return FALSE;
    HANDLE f = CreateFileA(temp, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, 0, NULL);
    BOOL ok = f != INVALID_HANDLE_VALUE;
    if (ok) {
        ok = write_all(f, defaultIni, sizeof(defaultIni)) && FlushFileBuffers(f);
        CloseHandle(f);
    }
    if (ok) ok = MoveFileA(temp, path);
    if (!ok) DeleteFileA(temp);
    return ok || regular_file(path);
}

static const char *install(const char *folder, const Variant *variant)
{
    char path[MAX_PATH], target[MAX_PATH], temp[MAX_PATH];
    Image image = {INVALID_HANDLE_VALUE, NULL, NULL};
    const char *error = NULL;
    if (!*folder || lstrlenA(folder) + 15 >= MAX_PATH) return "Choose a shorter game folder path.";
    join(path, folder, "NFS2SEA.EXE");
    if (!regular_file(path)) return missing;
    if (!verify(&image, path, SOURCE_SIZE, sourceHash)) error = unsupported;
    join(target, folder, "NFS2SED3D.EXE");
    if (!error && GetFileAttributesA(target) != INVALID_FILE_ATTRIBUTES) {
        if (!matches_target(target, variant)) error = outputConflict;
    } else if (!error) {
        if (!GetTempFileNameA(folder, "nfs", 0, temp)) error = writeError;
        else {
            HANDLE f = CreateFileA(temp, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, 0, NULL);
            BOOL ok = FALSE;
            if (f != INVALID_HANDLE_VALUE) {
                ok = generate(f, image.data, variant) && FlushFileBuffers(f);
                CloseHandle(f);
            }
            if (!ok || !matches_target(temp, variant)) error = writeError;
            else if (!MoveFileA(temp, target) && !matches_target(target, variant)) error = writeError;
            DeleteFileA(temp);
        }
    }
    close_image(&image);
    if (!error && !ensure_ini(folder)) error = iniError;
    return error;
}

static void browse(HWND dialog)
{
    IMalloc *allocator = NULL;
    if (FAILED(SHGetMalloc(&allocator))) return;
    char display[MAX_PATH], folder[MAX_PATH];
    BROWSEINFOA info = {0};
    info.hwndOwner = dialog;
    info.pszDisplayName = display;
    info.lpszTitle = "Select the game folder containing NFS2SEA.EXE.";
    info.ulFlags = BIF_RETURNONLYFSDIRS;
    LPITEMIDLIST item = SHBrowseForFolderA(&info);
    if (item) {
        if (SHGetPathFromIDListA(item, folder)) SetDlgItemTextA(dialog, 100, folder);
        IMalloc_Free(allocator, item);
    }
    IMalloc_Release(allocator);
}

static INT_PTR CALLBACK dialog_proc(HWND dialog, UINT msg, WPARAM w, LPARAM l)
{
    (void)l;
    char input[MAX_PATH], folder[MAX_PATH];
    if (msg == WM_INITDIALOG) {
        SendDlgItemMessageA(dialog, 100, EM_LIMITTEXT, MAX_PATH-1, 0);
        DWORD n = GetCurrentDirectoryA(MAX_PATH, folder);
        if (n && n < MAX_PATH) SetDlgItemTextA(dialog, 100, folder);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        EndDialog(dialog, 0);
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    switch (LOWORD(w)) {
    case 101: browse(dialog); return TRUE;
    case IDOK: {
        const Variant *variant = SendDlgItemMessageA(dialog, 102, BM_GETCHECK, 0, 0)
                               == BST_CHECKED ? &xp : &normal;
        const char *error = missing;
        if (GetDlgItemTextA(dialog, 100, input, MAX_PATH)) {
            DWORD n = GetFullPathNameA(input, MAX_PATH, folder, NULL);
            if (n && n < MAX_PATH) error = install(folder, variant);
        }
        if (error) MessageBoxA(dialog, error, title, MB_OK|MB_ICONEXCLAMATION);
        else {
            MessageBoxA(dialog, variant == &xp
                        ? "NFS2SED3D.EXE is ready with the Windows XP Fix enabled."
                        : "NFS2SED3D.EXE and NFS2SED3D.INI are ready in the selected folder.",
                        title, MB_OK|MB_ICONINFORMATION);
            EndDialog(dialog, 0);
        }
        return TRUE;
    }
    default: return FALSE;
    }
}

void __cdecl start(void)
{
    INT_PTR result = DialogBoxParamA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1), NULL, dialog_proc, 0);
    ExitProcess(result == -1);
}
