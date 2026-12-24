// ThunderOS's UEFI loader, grown out of boltkernel's: finds the screen, the kernel and the ACPI tables, asks what you want if there's something to choose, then gets out of the way.
#include <stdint.h>
#include "../kernel/loader.h"
#include "../kernel/letters.h"

typedef uint64_t UINTN;
typedef uint64_t EFI_STATUS;
typedef void    *EFI_HANDLE;
typedef uint16_t CHAR16;

#define EFIAPI __attribute__((ms_abi))
#define EFI_SUCCESS 0
#define EFI_ERR(x)  (0x8000000000000000ull | (x))

typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } EFI_GUID;

typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    void *reset;
    EFI_STATUS (EFIAPI *OutputString)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, CHAR16 *);
    void *TestString, *QueryMode, *SetMode, *SetAttribute, *ClearScreen, *SetCursorPosition;
    EFI_STATUS (EFIAPI *EnableCursor)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, unsigned char);
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

typedef struct { uint16_t ScanCode; CHAR16 UnicodeChar; } EFI_INPUT_KEY;
typedef struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL *, unsigned char);
    EFI_STATUS (EFIAPI *ReadKeyStroke)(struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL *, EFI_INPUT_KEY *);
    void *WaitForKey;
} EFI_SIMPLE_TEXT_INPUT_PROTOCOL;

typedef struct {
    uint32_t Version, HorizontalResolution, VerticalResolution, PixelFormat;
    uint32_t RedMask, GreenMask, BlueMask, ReservedMask;
    uint32_t PixelsPerScanLine;
} EFI_GOP_MODE_INFO;
typedef struct {
    uint32_t MaxMode, Mode;
    EFI_GOP_MODE_INFO *Info;
    UINTN SizeOfInfo;
    uint64_t FrameBufferBase;
    UINTN FrameBufferSize;
} EFI_GOP_MODE;
typedef struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *QueryMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL *, uint32_t,
                                   UINTN *, EFI_GOP_MODE_INFO **);
    EFI_STATUS (EFIAPI *SetMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL *, uint32_t);
    EFI_STATUS (EFIAPI *Blt)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL *, uint32_t *, int, UINTN, UINTN, UINTN, UINTN, UINTN, UINTN, UINTN);
    EFI_GOP_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

typedef struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (EFIAPI *Open)(struct EFI_FILE_PROTOCOL *, struct EFI_FILE_PROTOCOL **, CHAR16 *, uint64_t, uint64_t);
    EFI_STATUS (EFIAPI *Close)(struct EFI_FILE_PROTOCOL *);
    void *Delete;
    EFI_STATUS (EFIAPI *Read)(struct EFI_FILE_PROTOCOL *, UINTN *, void *);
    EFI_STATUS (EFIAPI *Write)(struct EFI_FILE_PROTOCOL *, UINTN *, void *);
    EFI_STATUS (EFIAPI *GetPosition)(struct EFI_FILE_PROTOCOL *, uint64_t *);
    EFI_STATUS (EFIAPI *SetPosition)(struct EFI_FILE_PROTOCOL *, uint64_t);
    void *GetInfo, *SetInfo;
    EFI_STATUS (EFIAPI *Flush)(struct EFI_FILE_PROTOCOL *);
} EFI_FILE_PROTOCOL;
typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *, EFI_FILE_PROTOCOL **);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef struct {
    uint32_t Revision; EFI_HANDLE ParentHandle; void *SystemTable;
    EFI_HANDLE DeviceHandle;
    void *FilePath, *Reserved, *LoadOptions; uint32_t LoadOptionsSize;
    void *ImageBase; uint64_t ImageSize;
} EFI_LOADED_IMAGE_PROTOCOL;

typedef struct {
    uint32_t Type; uint32_t pad;
    uint64_t PhysicalStart, VirtualStart, NumberOfPages, Attribute;
} EFI_MEMORY_DESCRIPTOR;

typedef struct {
    char hdr[24];
    void *RaiseTPL, *RestoreTPL;
    EFI_STATUS (EFIAPI *AllocatePages)(int, int, UINTN, uint64_t *);
    EFI_STATUS (EFIAPI *FreePages)(uint64_t, UINTN);
    EFI_STATUS (EFIAPI *GetMemoryMap)(UINTN *, EFI_MEMORY_DESCRIPTOR *, UINTN *, UINTN *, uint32_t *);
    EFI_STATUS (EFIAPI *AllocatePool)(int, UINTN, void **);
    EFI_STATUS (EFIAPI *FreePool)(void *);
    void *CreateEvent, *SetTimer, *WaitForEvent, *SignalEvent, *CloseEvent, *CheckEvent;
    void *InstallProtocolInterface, *ReinstallProtocolInterface, *UninstallProtocolInterface;
    EFI_STATUS (EFIAPI *HandleProtocol)(EFI_HANDLE, EFI_GUID *, void **);
    void *Reserved, *RegisterProtocolNotify, *LocateHandle, *LocateDevicePath, *InstallConfigurationTable;
    EFI_STATUS (EFIAPI *LoadImage)(unsigned char, EFI_HANDLE, void *, void *, UINTN, EFI_HANDLE *);
    EFI_STATUS (EFIAPI *StartImage)(EFI_HANDLE, UINTN *, CHAR16 **);
    void *Exit; EFI_STATUS (EFIAPI *UnloadImage)(EFI_HANDLE);
    EFI_STATUS (EFIAPI *ExitBootServices)(EFI_HANDLE, UINTN);
    void *GetNextMonotonicCount;
    EFI_STATUS (EFIAPI *Stall)(UINTN microseconds);
    EFI_STATUS (EFIAPI *SetWatchdogTimer)(UINTN, uint64_t, UINTN, CHAR16 *);
    EFI_STATUS (EFIAPI *ConnectController)(EFI_HANDLE, EFI_HANDLE *, void *, unsigned char); EFI_STATUS (EFIAPI *DisconnectController)(EFI_HANDLE, EFI_HANDLE, EFI_HANDLE);
    void *OpenProtocol, *CloseProtocol, *OpenProtocolInformation;
    void *ProtocolsPerHandle;
    EFI_STATUS (EFIAPI *LocateHandleBuffer)(int, EFI_GUID *, void *, UINTN *, EFI_HANDLE **);
    EFI_STATUS (EFIAPI *LocateProtocol)(EFI_GUID *, void *, void **);
} EFI_BOOT_SERVICES;

typedef struct {
    char hdr[24]; void *GetTime, *SetTime, *GetWakeupTime, *SetWakeupTime, *SetVirtualAddressMap, *ConvertPointer;
    EFI_STATUS (EFIAPI *GetVariable)(CHAR16 *, EFI_GUID *, uint32_t *, UINTN *, void *);
    void *GetNextVariableName;
    EFI_STATUS (EFIAPI *SetVariable)(CHAR16 *, EFI_GUID *, uint32_t, UINTN, void *);
    void *GetNextHighMonotonicCount;
    void (EFIAPI *ResetSystem)(int, EFI_STATUS, UINTN, void *);
} EFI_RUNTIME_SERVICES;

typedef struct EFI_BLOCK_IO_PROTOCOL {
    uint64_t Revision; struct { uint32_t id; uint8_t removable, present, logical, ro, caching; uint32_t size, align; uint64_t last; } *Media;
    void *Reset;
    EFI_STATUS (EFIAPI *ReadBlocks)(struct EFI_BLOCK_IO_PROTOCOL *, uint32_t, uint64_t, UINTN, void *);
} EFI_BLOCK_IO_PROTOCOL;

typedef struct {
    char hdr[24];
    CHAR16 *FirmwareVendor; uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle; EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn;
    EFI_HANDLE ConsoleOutHandle; EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle; void *StdErr;
    EFI_RUNTIME_SERVICES *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINTN ntab; struct { EFI_GUID id; void *at; } *tab;
} EFI_SYSTEM_TABLE;

#define AllocateAnyPages   0
#define AllocateMaxAddress 1
#define AllocateAddress    2
#define EfiLoaderData      2
#define EfiBootServicesData 4
#define EfiConventionalMemory 7

static EFI_GUID GOP_GUID   = {0x9042a9de,0x23dc,0x4a38,{0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
static EFI_GUID LIP_GUID   = {0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static EFI_GUID SFS_GUID   = {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};

struct bootinfo {
    uint64_t fb_addr;
    uint32_t fb_width, fb_height, fb_pitch, fb_bpp;
    uint32_t e820_count;
    uint32_t e820_addr;
    uint32_t boot_flags;
    uint32_t boot_drive;
} __attribute__((packed));

#define BOOT_UEFI 8u
#define BOOT_EXT  0x80000000u

struct e820 { uint64_t base, len; uint32_t type; uint32_t acpi; } __attribute__((packed));
_Static_assert(sizeof(struct e820) == 24, "E820 stride must match mm/pmm.c");

#define KERNEL_PHYS 0x100000ull
#define PAGE 0x1000ull

static EFI_BOOT_SERVICES *BS;
static EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out;
static EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *In;

static void print(const char *s) {
    CHAR16 buf[128]; int i = 0;
    while (*s && i < 126) { if (*s == '\n') buf[i++] = '\r'; buf[i++] = (CHAR16)*s++; }
    buf[i] = 0;
    Out->OutputString(Out, buf);
}

#define LOADER_MAX_ADDR 0xFFFFFFFFull

static uint64_t alloc_kind(int kind, UINTN n) {
    uint64_t addr = LOADER_MAX_ADDR;
    if (BS->AllocatePages(AllocateMaxAddress, kind, n, &addr) != EFI_SUCCESS) return 0;
    return addr;
}
static uint64_t alloc_pages(UINTN n) { return alloc_kind(EfiLoaderData, n); }      // stays out of the kernel's way
static uint64_t borrow(UINTN n) { return alloc_kind(EfiBootServicesData, n); }     // it gets this back as soon as it runs
void *memset(void *p, int c, UINTN n) { uint8_t *b = p; while (n--) *b++ = (uint8_t)c; return p; }
void *memcpy(void *d, const void *s, UINTN n) { uint8_t *a = d; const uint8_t *b = s; while (n--) *a++ = *b++; return d; }
static void zero(void *p, UINTN n) { uint8_t *b = p; for (UINTN i = 0; i < n; i++) b[i] = 0; }

static int cpu_has_1g_pages(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(0x80000000u), "c"(0u));
    if (a < 0x80000001u) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(0x80000001u), "c"(0u));
    return (d >> 26) & 1;
}

static void map_gig(uint64_t *pdpt_i, uint64_t addr) {
    uint64_t g = addr >> 30;
    if (g < 4 || g >= 512 || pdpt_i[g]) return;
    uint64_t pd = alloc_pages(1);
    if (!pd) return;
    uint64_t *e = (uint64_t *)pd;
    for (uint64_t i = 0; i < 512; i++)
        e[i] = ((g << 30) + i * 0x200000ull) | 0x83;
    pdpt_i[g] = pd | 3;
}

static int same(EFI_GUID *a, EFI_GUID *b) { uint8_t *x = (void *)a, *y = (void *)b; for (int i = 0; i < 16; i++) if (x[i] != y[i]) return 0; return 1; }
static void append(char *d, const char *s) { int i = 0; while (d[i]) i++; while (*s && i < 254) d[i++] = *s++; d[i] = 0; }
static void number(char *s, uint32_t v) { char b[11]; int n = 10; b[10] = 0; do b[--n] = (char)('0' + v % 10); while (v /= 10); append(s, b + n); }
static uint64_t tsc(void) { uint32_t a, d; __asm__ volatile("rdtsc" : "=a"(a), "=d"(d)); return (uint64_t)d << 32 | a; }

// ---- The picture: dark, and a bolt in the middle. The kernel draws the very same one, so nothing jumps when it takes over.
enum { BACK = 0x15171C, ROW = 0x262A31, GREY = 0x9CA1AC, WHITE = 0xECEDEF, AMBER = 0xF2B63C };
static EFI_GRAPHICS_OUTPUT_PROTOCOL *G; static int W, H, Z = 1; static uint32_t *px;
static uint32_t mix(uint32_t a, uint32_t b, int k, int of) { uint32_t r = 0; for (int i = 0; i < 24; i += 8) { int x = a >> i & 255, y = b >> i & 255; r |= (uint32_t)(x + (y - x) * k / of) << i; } return r; }
static void box(int x, int y, int w, int h, uint32_t c) { if (x < 0) w += x, x = 0; if (y < 0) h += y, y = 0; if (x + w > W) w = W - x; if (y + h > H) h = H - y; if (w > 0 && h > 0) G->Blt(G, &c, 0, 0, 0, (UINTN)x, (UINTN)y, (UINTN)w, (UINTN)h, 0); }
static void show(int x, int y, int w, int h) { if (x >= 0 && y >= 0 && x + w <= W && y + h <= H && w > 0) G->Blt(G, px, 2, 0, 0, (UINTN)x, (UINTN)y, (UINTN)w, (UINTN)h, 0); }
static int wide(const char *s) { int w = 0; for (; *s; s++) if (*s >= 32 && *s < 127) w += let_w[*s - 32]; return w * Z; }
static void text(int x, int y, const char *s, uint32_t fg, uint32_t bg) {
    int w = wide(s), at = 0; if (!w || w > W) return;
    for (int i = 0; i < w * LET_H * Z; i++) px[i] = bg;
    for (; *s; s++) {
        if (*s < 32 || *s > 126) continue;
        int c = *s - 32, cw = let_w[c], row = (cw + 1) / 2;
        for (int j = 0; j < LET_H * Z; j++) for (int i = 0; i < cw * Z; i++) { uint8_t b = let_px[let_at[c] + j / Z * row + i / Z / 2]; int a = i / Z & 1 ? b & 15 : b >> 4; if (a) px[j * w + at + i] = mix(bg, fg, a, 15); }
        at += cw * Z;
    }
    show(x, y, w, LET_H * Z);
}
static void middle(int y, const char *s, uint32_t fg) { box(0, y, W, LET_H * Z, BACK); text((W - wide(s)) / 2, y, s, fg, BACK); }
static void bolt(int cy, int k) {
    static const signed char p[6][2] = { { 10, -46 }, { -32, 6 }, { -4, 6 }, { -12, 46 }, { 32, -10 }, { 3, -10 } };
    for (int y = -k; y < k; y++) for (int x = -k; x < k; x++) {
        int hit = 0; for (int s = 0; s < 16; s++) {                 // 16 looks per pixel, or the edges get teeth
            int in = 0, X = (x * 8 + s % 4 * 2 + 1) * 100, Y = (y * 8 + s / 4 * 2 + 1) * 50;
            for (int i = 0, j = 5; i < 6; j = i++) if ((p[i][1] * k * 8 > Y) != (p[j][1] * k * 8 > Y) && X / 2 < (p[j][0] - p[i][0]) * ((Y - p[i][1] * k * 8) / (p[j][1] - p[i][1])) + p[i][0] * k * 8) in = !in;
            hit += in;
        }
        px[(y + k) * 2 * k + x + k] = mix(BACK, AMBER, hit, 16);
    }
    show(W / 2 - k, cy - k, 2 * k, 2 * k);
}
static void calm(void) { box(0, 0, W, H, BACK); bolt(H / 2, H / 9); }
static int under(void) { return H / 2 + H / 9 + H / 16; }
static void die(const char *s) {
    static char t[200]; append(t, "ThunderOS can't start: "); append(t, s);
    if (G) { calm(); middle(under(), t, WHITE); } else { print("\n  "); print(t); print("\n"); }
    BS->SetWatchdogTimer(0, 0, 0, 0); for (;;) BS->Stall(1000000);
}

// ---- Dropping a newer thunderos.iso onto the stick, as a plain file, is how a stick gets updated. Only this very stick gets looked at.
static EFI_GUID DPP_GUID = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static char made[16]; static uint8_t sec[4096] __attribute__((aligned(4096)));           // when what we're about to start was built: YYYYMMDDHHMMSS
static UINTN disk_part(const uint8_t *p) { for (UINTN n = 0; p[n] != 0x7F && n < 4096; n += p[n + 2] | (UINTN)p[n + 3] << 8) { if (p[n] == 4 && p[n + 1] == 1) return n; if (!(p[n + 2] | p[n + 3])) break; } return 0; }      // the device path up to where it says which partition
static int read_at(EFI_FILE_PROTOCOL *f, uint64_t at, void *to, UINTN n) { UINTN k = n; return f->SetPosition(f, at) == EFI_SUCCESS && f->Read(f, &k, to) == EFI_SUCCESS && k == n; }
static int iso_name(const CHAR16 *n) { const char *w = "thunderos", *e = ".iso"; int l = 0; while (n[l]) l++; if (l < 13) return 0; for (int i = 0; i < 9; i++) if ((n[i] | 32) != w[i]) return 0; for (int i = 0; i < 4; i++) if ((n[l - 4 + i] | (i ? 32 : 0)) != e[i]) return 0; return 1; }
static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static EFI_FILE_PROTOCOL *find_iso(EFI_HANDLE me) {
    static uint8_t e[1024]; uint8_t *a = 0, *b; EFI_HANDLE *h = 0; UINTN n = 0, l; EFI_FILE_PROTOCOL *got = 0, *root, *f; EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    if (BS->HandleProtocol(me, &DPP_GUID, (void **)&a) != EFI_SUCCESS || !a || !(l = disk_part(a)) || BS->LocateHandleBuffer(2, &SFS_GUID, 0, &n, &h) != EFI_SUCCESS) return 0;
    for (UINTN i = 0; i < n; i++) {
        if (BS->HandleProtocol(h[i], &DPP_GUID, (void **)&b) != EFI_SUCCESS || !b || disk_part(b) != l) continue;
        UINTN k = 0; while (k < l && a[k] == b[k]) k++; if (k < l) continue;
        fs = 0; root = 0; if (BS->HandleProtocol(h[i], &SFS_GUID, (void **)&fs) != EFI_SUCCESS || !fs || fs->OpenVolume(fs, &root) != EFI_SUCCESS || !root) continue;
        for (int c = 0; c < 2000; c++) {
            UINTN z = sizeof e - 2; if (root->Read(root, &z, e) != EFI_SUCCESS || !z) break;
            CHAR16 *nm = (void *)(e + 80); if (e[72] & 16 || !iso_name(nm) || root->Open(root, &f, nm, 1, 0) != EFI_SUCCESS) continue;
            int ok = 0, d = 0; if (read_at(f, 32768, sec, 2048) && sec[1] == 'C' && sec[2] == 'D' && *(uint64_t *)(e + 8) >= le32(sec + 80) * 2048ull) { while (d < 14 && sec[813 + d] == (uint8_t)made[d]) d++; ok = d < 14 && sec[813 + d] > (uint8_t)made[d]; }       // a copy that was cut short doesn't count
            if (!ok) { f->Close(f); continue; }
            for (d = 0; d < 14; d++) made[d] = (char)sec[813 + d]; if (got) got->Close(got); got = f;
        }
        root->Close(root);
    }
    return got;
}
// The kernel in there sits in the piece that old BIOSes start from. It comes with a checksum, so a bad copy gets noticed here and not later.
static uint64_t iso_kernel(EFI_FILE_PROTOCOL *f, uint64_t to, uint64_t room) {
    if (!read_at(f, 22 * 2048, sec, 2048)) return 0;
    for (uint32_t o = 0, at; o < 2000 && sec[o] >= 34; o += sec[o]) {
        if (sec[o + 33] != 'B' || sec[o + 34] != 'I' || sec[o + 35] != 'O') continue;
        at = le32(sec + o + 2); if (!read_at(f, at * 2048ull + 16384, sec, 2048) || sec[0] != 'B' || sec[4] != 'B' || le32(sec + 8) != 2) return 0;
        uint32_t s = 0, n = le32(sec + 16) * 512; if (n > room || !read_at(f, at * 2048ull + le32(sec + 12) * 512ull, (void *)to, n)) return 0;
        for (uint32_t i = 0; i < n / 4; i++) s += ((uint32_t *)to)[i]; return s == le32(sec + 28) ? le32(sec + 20) : 0;
    }
    return 0;
}

// ---- The other things a PC can start. The installer leaves a list, NAME|WHAT on each line: a file ending in .efi, or words for the kernel.
struct way { char name[48], what[120]; };
static struct way ways[16]; static int nways; static EFI_HANDLE Me, Disk; static EFI_RUNTIME_SERVICES *RT;
static EFI_GUID BIO_GUID = { 0x964e5b21, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } }, VARS = { 0x8be4df61, 0x93ca, 0x11d2, { 0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c } };
static void way(const char *n, const char *w) { if (nways == 16) return; struct way *v = &ways[nways++]; int i = 0; for (; n[i] && i < 47; i++) v->name[i] = n[i]; v->name[i] = 0; for (i = 0; w[i] && i < 119; i++) v->what[i] = w[i]; v->what[i] = 0; }
static int is_efi(const char *w) { int l = 0; while (w[l]) l++; return l > 4 && w[l - 4] == '.' && (w[l - 3] | 32) == 'e' && (w[l - 2] | 32) == 'f' && (w[l - 1] | 32) == 'i'; }
static void read_ways(EFI_FILE_PROTOCOL *root) {
    static char b[2048]; EFI_FILE_PROTOCOL *f; UINTN n = sizeof b - 1; if (root->Open(root, &f, u"\\thunder\\menu", 1, 0) != EFI_SUCCESS) return;
    if (f->Read(f, &n, b) != EFI_SUCCESS) n = 0;
    f->Close(f); b[n] = 0;
    for (char *p = b; *p;) { char *n0 = p, *w = 0; while (*p && *p != '\n') { if (*p == '|' && !w) { *p = 0; w = p + 1; } if (*p == '\r') *p = 0; p++; } if (*p) *p++ = 0; if (*n0 && w) way(n0, w); }
}
// The disk that has this file: ours first, then all the others. The path comes back the way the firmware likes it.
static EFI_HANDLE has(const char *what, CHAR16 *path) {
    int i = 0; if (what[0] != '/' && what[0] != '\\') path[i++] = '\\'; for (; *what && i < 126; what++) path[i++] = *what == '/' ? '\\' : (CHAR16)*what; path[i] = 0;
    EFI_HANDLE *h = 0; UINTN n = 0; BS->LocateHandleBuffer(2, &SFS_GUID, 0, &n, &h);
    for (UINTN k = 0; k <= n; k++) {
        EFI_HANDLE d = k ? h[k - 1] : Disk; EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = 0; EFI_FILE_PROTOCOL *r = 0, *f = 0;
        if (BS->HandleProtocol(d, &SFS_GUID, (void **)&fs) != EFI_SUCCESS || !fs || fs->OpenVolume(fs, &r) != EFI_SUCCESS || !r) continue;
        int ok = r->Open(r, &f, path, 1, 0) == EFI_SUCCESS; if (ok) f->Close(f);
        r->Close(r); if (ok) return d;
    }
    return 0;
}
// With BitLocker, Windows wants to be started by the PC itself. Anybody in between, and it asks for a key with 48 digits.
static int locked(void) {
    EFI_HANDLE *h = 0; UINTN n = 0; if (BS->LocateHandleBuffer(2, &BIO_GUID, 0, &n, &h) != EFI_SUCCESS) return 0;
    for (UINTN i = 0; i < n; i++) { EFI_BLOCK_IO_PROTOCOL *b = 0; if (BS->HandleProtocol(h[i], &BIO_GUID, (void **)&b) != EFI_SUCCESS || !b || !b->Media->present || !b->Media->logical || b->Media->size > sizeof sec) continue;
        if (b->ReadBlocks(b, b->Media->id, 0, b->Media->size, sec) == EFI_SUCCESS && *(uint64_t *)(sec + 3) == 0x2D53462D4556462Dull) return 1; }
    return 0;
}
static int again_as(const CHAR16 *file) {
    static uint16_t ord[128]; static uint8_t v[2048]; UINTN n = sizeof ord; if (RT->GetVariable(u"BootOrder", &VARS, 0, &n, ord) != EFI_SUCCESS) return 0;
    const CHAR16 *name = file; for (const CHAR16 *p = file; *p; p++) if (*p == '\\') name = p + 1;
    for (UINTN i = 0; i < n / 2; i++) {
        CHAR16 nm[9] = u"Boot0000"; for (int k = 0; k < 4; k++) { int d = ord[i] >> (12 - k * 4) & 15; nm[4 + k] = (CHAR16)(d < 10 ? '0' + d : 'A' + d - 10); }
        UINTN z = sizeof v; if (RT->GetVariable(nm, &VARS, 0, &z, v) != EFI_SUCCESS) continue;
        for (UINTN o = 6; o + 2 < z; o++) { UINTN k = 0; while (name[k] && o + k * 2 + 1 < z && (v[o + k * 2] | 32) == (uint8_t)(name[k] | 32) && !v[o + k * 2 + 1]) k++; if (name[k] || k < 5) continue; if (RT->SetVariable(u"BootNext", &VARS, 7, 2, &ord[i]) == EFI_SUCCESS) RT->ResetSystem(1, 0, 0, 0); return 0; }
    }
    return 0;
}
static void hand_over(const char *what) {
    static CHAR16 path[128]; static uint8_t dp[2048]; uint8_t *a = 0; EFI_HANDLE d = has(what, path), h = 0; if (!d) return;
    if (locked()) again_as(path);
    if (BS->HandleProtocol(d, &DPP_GUID, (void **)&a) != EFI_SUCCESS || !a) return;
    UINTN n = 0, l = 0; while (a[n] != 0x7F && n < 1500) { UINTN k = a[n + 2] | (UINTN)a[n + 3] << 8; if (k < 4) return; n += k; } memcpy(dp, a, n);
    while (path[l]) l++;
    l = (l + 1) * 2; dp[n] = 4; dp[n + 1] = 4; dp[n + 2] = (uint8_t)(l + 4); dp[n + 3] = (uint8_t)((l + 4) >> 8); memcpy(dp + n + 4, path, l); n += l + 4; dp[n] = 0x7F; dp[n + 1] = 0xFF; dp[n + 2] = 4; dp[n + 3] = 0;
    if (BS->LoadImage(0, Me, dp, 0, 0, &h) != EFI_SUCCESS) return;
    box(0, 0, W, H, 0); BS->SetWatchdogTimer(300, 0, 0, 0); BS->StartImage(h, 0, 0); BS->SetWatchdogTimer(0, 0, 0, 0);
}

// ---- Choosing. Arrows and Enter, or the number. With secs, the first one starts by itself unless a key says somebody's there.
static int key(EFI_INPUT_KEY *k) { return In && In->ReadKeyStroke(In, k) == EFI_SUCCESS; }
static int choose(const char *const *name, int n, int secs) {
    int at = 0, was = -1, said = -1, left = secs * 50, w = 360 * Z, y0 = H * 2 / 5, h = 44 * Z, foot; EFI_INPUT_KEY k; if (h * n > H - y0 - 3 * LET_H * Z) h = (H - y0 - 3 * LET_H * Z) / n;
    for (int i = 0; i < n; i++) if (wide(name[i]) + 48 * Z > w) w = wide(name[i]) + 48 * Z;
    int x = (W - w) / 2; foot = y0 + n * h + LET_H * Z; box(0, 0, W, H, BACK); bolt(H / 5, H / 12); BS->SetWatchdogTimer(0, 0, 0, 0);
    for (;;) {
        if (at != was) { for (int i = 0; i < n; i++) if (was < 0 || i == at || i == was) { uint32_t bg = i == at ? ROW : BACK; box(x, y0 + i * h, w, h - 2 * Z, bg); text(x + 24 * Z, y0 + i * h + (h - 2 * Z - LET_H * Z) / 2, name[i], i == at ? WHITE : GREY, bg); } was = at; }
        if (secs) {
            int s = (left + 49) / 50; if (s != said) { static char t[64]; t[0] = 0; append(t, name[0]); append(t, " starts in "); number(t, (uint32_t)s); middle(foot, t, GREY); said = s; }
            if (left-- <= 0) return 0;
        } else if (said != -2) { middle(foot, "Arrow keys to choose, Enter to start", GREY); said = -2; }
        if (!key(&k)) { BS->Stall(20000); continue; }
        secs = 0;
        if (k.ScanCode == 1) at = (at + n - 1) % n;
        else if (k.ScanCode == 2) at = (at + 1) % n;
        else if (k.UnicodeChar == '\r' || k.UnicodeChar == ' ') return at;
        else if (k.UnicodeChar > '0' && k.UnicodeChar <= '0' + n) return k.UnicodeChar - '1';
    }
}
// A log from last time that ends without a goodbye: something went wrong, so be a little more patient with whoever wants to do something about it.
static int limped(void) { for (int i = 0; i < 4; i++) { static const uint32_t at[] = { 0x6000000, 0xA000000, 0x14000000, 0x28000000 }; const uint64_t *m = (void *)(uint64_t)at[i]; if (m[0] == 0x4F7265646E756854ull && m[1] == 0x31737065656B2053ull) return (uint32_t)m[2] == 1 || (uint32_t)m[2] == 3; } return 0; }
static const char *pick(int live) {
    EFI_INPUT_KEY k; const char *name[17]; int idx[17], n = 0, others = 0; for (int i = 0; i < 64 && key(&k); i++) {}       // whatever got typed into the PC's own menu isn't for us
    for (int i = 0; i < nways; i++) others += is_efi(ways[i].what);
    if (others) {
        for (int i = 0; i < nways; i++) if (!i || is_efi(ways[i].what)) { idx[n] = i; name[n++] = ways[i].name; }
        name[n] = "More ways to start"; int c = choose(name, n + 1, 5); if (c < n) return ways[idx[c]].what;
    } else {
        int wait = live ? 50 : limped() ? 125 : 25, hit = 0; calm(); if (live || wait > 25) middle(under(), "Press any key for more ways to start", GREY);
        for (int i = 0; i < wait && !(hit = key(&k)); i++) BS->Stall(20000);
        if (!hit) { if (live || wait > 25) box(0, under(), W, LET_H * Z, BACK); return ""; }
    }
    for (n = 0; n < nways; n++) name[n] = ways[n].name;
    return ways[choose(name, n, 0)].what;
}
// An update brings its own kernel, and that one gets two chances. The count goes down before it starts, because afterwards may never come.
static EFI_FILE_PROTOCOL *newer(EFI_FILE_PROTOCOL *root, char *cmd) {
    EFI_FILE_PROTOCOL *t = 0, *f = 0; char c = 0; UINTN n = 1; int rw = root->Open(root, &t, u"\\thunder\\try", 3, 0) == EFI_SUCCESS; if (!rw && root->Open(root, &t, u"\\thunder\\try", 1, 0) != EFI_SUCCESS) return 0;
    if (rw && t->Read(t, &n, &c) == EFI_SUCCESS && n == 1 && c > '0' && c <= '9' && root->Open(root, &f, u"\\thunder\\kernel.new", 1, 0) == EFI_SUCCESS) {
        c--; if (t->SetPosition(t, 0) == EFI_SUCCESS && t->Write(t, &n, &c) == EFI_SUCCESS && n == 1 && t->Flush(t) == EFI_SUCCESS) { t->Close(t); append(cmd, " update=try"); return f; }
        f->Close(f);
    }
    t->Close(t); append(cmd, " update=failed"); return 0;
}
static uint64_t load(EFI_FILE_PROTOCOL *f, uint64_t to, uint64_t room) { uint64_t t = 0; for (;;) { UINTN n = 0x100000; if (t + n > room || f->Read(f, &n, (uint8_t *)to + t) != EFI_SUCCESS) { t = 0; break; } if (!n) break; t += n; } f->Close(f); return t; }

// The size a monitor is really made of. It says so itself, in the first timing it lists.
struct edid { uint32_t n; uint8_t *d; };
static uint32_t mon_w, mon_h;
static uint32_t score(EFI_GRAPHICS_OUTPUT_PROTOCOL *g, uint32_t mw, uint32_t mh, uint32_t yw, uint32_t yh, uint32_t *best);
static EFI_GUID EDID[2] = { { 0xbd8c1056, 0x9f36, 0x44ec, { 0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86 } }, { 0x1c0c34f6, 0xd380, 0x41fa, { 0xa0, 0x49, 0x8a, 0xd0, 0x6c, 0x1a, 0x66, 0xaa } } };
static int edid_size(EFI_HANDLE h, uint32_t *w, uint32_t *t, struct bootmore *b) {
    for (int i = 0; i < 2; i++) {
        struct edid *e = 0; if (BS->HandleProtocol(h, &EDID[i], (void **)&e) != EFI_SUCCESS || !e || e->n < 128 || !e->d) continue;
        const uint8_t *d = e->d; if (d[0] || d[1] != 0xFF || d[6] != 0xFF || d[7]) continue;
        if (b->said < 2) memcpy(b->edid[b->said++], d, 128);
        for (d += 54; d < e->d + 126; d += 18) {
            if (!(d[0] | d[1])) continue;      // that's a name or something, not a timing
            *w = d[2] | (d[4] & 0xF0u) << 4; *t = (d[5] | (d[7] & 0xF0u) << 4) << (d[17] >> 7); if (*w >= 640 && *t >= 480) return 1;
        }
    }
    return 0;
}
// A PC can have several: two graphics chips, or one with a monitor on each plug. The first one with a monitor is the one to draw on.
static struct { EFI_GRAPHICS_OUTPUT_PROTOCOL *g; uint32_t w, h; } scr[4]; static int nscr;
static EFI_GRAPHICS_OUTPUT_PROTOCOL *find_screen(struct bootmore *b, int all) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *g = 0; UINTN n = 0; EFI_HANDLE *h = 0; b->gops = 0;
    if (BS->LocateHandleBuffer(2, &GOP_GUID, 0, &n, &h) != EFI_SUCCESS) n = 0;
    b->gops = (uint32_t)n;
    for (int go = 0; go <= all; go++) for (UINTN i = 0; i < n && nscr < 4; i++) {
        uint32_t w = 0, t = 0; if (BS->HandleProtocol(h[i], &GOP_GUID, (void **)&g) != EFI_SUCCESS || !g || !g->Mode || !g->Mode->Info || edid_size(h[i], &w, &t, b) == go) continue;
        int k = 0; while (k < nscr && scr[k].g != g && (!g->Mode->FrameBufferBase || scr[k].g->Mode->FrameBufferBase != g->Mode->FrameBufferBase)) k++;
        if (k == nscr) { scr[k].g = g; scr[k].w = w; scr[k].h = t; nscr++; }
    }
    if (!nscr) {       // nobody's monitor spoke up. Maybe it's listed somewhere else
        if (BS->LocateProtocol(&GOP_GUID, 0, (void **)&scr[0].g) != EFI_SUCCESS || !scr[0].g) return 0;
        nscr = 1; UINTN ne = 0; EFI_HANDLE *he = 0; for (int e = 0; e < 2 && !scr[0].w; e++) if (BS->LocateHandleBuffer(2, &EDID[e], 0, &ne, &he) == EFI_SUCCESS) for (UINTN i = 0; i < ne && !scr[0].w; i++) edid_size(he[i], &scr[0].w, &scr[0].h, b);
        // With two monitors the first picture can be a made-up one that only does what both can. The real ones are further down the list
        uint32_t mw = scr[0].w ? scr[0].w : 1920, mh = scr[0].w ? scr[0].h : 1080, m = 0, top = score(scr[0].g, mw, mh, 0, 0, &m); EFI_GOP_MODE_INFO *q = 0; UINTN z = 0;
        if (scr[0].g->QueryMode(scr[0].g, m, &z, &q) != EFI_SUCCESS || !q || q->HorizontalResolution < 1600) for (UINTN i = 0; i < n; i++) if (BS->HandleProtocol(h[i], &GOP_GUID, (void **)&g) == EFI_SUCCESS && g && g->Mode && g->Mode->Info) { uint32_t v = score(g, mw, mh, 0, 0, &m); if (v > top) { top = v; scr[0].g = g; } }
    }
    mon_w = scr[0].w; mon_h = scr[0].h; return scr[0].g;
}
static uint32_t word_size(const char *cmd, const char *w, uint32_t *h) {
    *h = 0;         // always. Left unset, the compiler takes it that the word is always there, and looks for it through all of memory
    for (const char *p = cmd; *p; p++) { int i = 0; while (w[i] && p[i] == w[i]) i++; if (w[i] || (p > cmd && p[-1] != ' ')) continue; uint32_t a = 0, b = 0; for (p += i; *p >= '0' && *p <= '9'; p++) a = a * 10 + (uint32_t)(*p - '0'); if (*p == 'x') for (p++; *p >= '0' && *p <= '9'; p++) b = b * 10 + (uint32_t)(*p - '0'); *h = b; return b ? a : 0; }
    return 0;
}
static int has_word(const char *cmd, const char *w) { for (const char *p = cmd; *p; p++) { int i = 0; while (w[i] && p[i] == w[i]) i++; if (!w[i] && (p == cmd || p[-1] == ' ') && (!p[i] || p[i] == ' ')) return 1; } return 0; }
static void sizes(EFI_GRAPHICS_OUTPUT_PROTOCOL *g, struct bootmore *b) {
    for (uint32_t m = 0; m < g->Mode->MaxMode && b->n < 64; m++) {
        EFI_GOP_MODE_INFO *q = 0; UINTN z = 0; if (g->QueryMode(g, m, &z, &q) != EFI_SUCCESS || !q || q->PixelFormat > 1 || q->HorizontalResolution < 800) continue;
        uint32_t i = 0; while (i < b->n && (b->wh[i][0] != q->HorizontalResolution || b->wh[i][1] != q->VerticalResolution)) i++;
        if (i == b->n) { b->wh[i][0] = (uint16_t)q->HorizontalResolution; b->wh[i][1] = (uint16_t)q->VerticalResolution; b->n++; }
    }
}
// The monitor's own size. If it can't be had, the biggest of the same shape, and if nobody knows anything 1920x1080.
static uint32_t score(EFI_GRAPHICS_OUTPUT_PROTOCOL *g, uint32_t mw, uint32_t mh, uint32_t yw, uint32_t yh, uint32_t *best) {
    uint32_t was = g->Mode->Mode, top = 0; *best = was;
    for (uint32_t m = 0; m < g->Mode->MaxMode; m++) {
        EFI_GOP_MODE_INFO *q = 0; UINTN z = 0; if (g->QueryMode(g, m, &z, &q) != EFI_SUCCESS || !q || q->PixelFormat > 1) continue;
        uint32_t w = q->HorizontalResolution, h = q->VerticalResolution, v = 0;
        if (yw && w == yw && h == yh) v = 0xFFFFFFFF;
        else if (w == mw && h == mh) v = 0xFFFFFFF0;
        else if (w <= mw && h <= mh) { int32_t off = (int32_t)(w * 1000 / h) - (int32_t)(mw * 1000 / mh); v = w / 16 * (h / 16) + (off > -20 && off < 20 && w >= 1280 ? 0x1000000 : 0); }
        if (v > top || (v == top && m == was)) { top = v; *best = m; }
    }
    return top;
}
static void pick_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *g, uint32_t mw, uint32_t mh, const char *cmd) {
    uint32_t yh, yw = word_size(cmd, "mode=", &yh), was = g->Mode->Mode, best; if (!mw) { mw = 1920; mh = 1080; }
    score(g, mw, mh, yw, yh, &best);
    if (best != was && g->SetMode(g, best) != EFI_SUCCESS) g->SetMode(g, was);
}
// The other monitors: at their own size, and black until the desktop gets there.
static void others(struct bootmore *b) {
    for (int i = 0; i < nscr; i++) {
        EFI_GOP_MODE *m = scr[i].g->Mode; EFI_GOP_MODE_INFO *q = m->Info; if (!m->FrameBufferBase || q->PixelFormat > 1) { if (!i) return; continue; }
        int same = 0; for (uint32_t k = 0; k < b->scrs; k++) same |= b->scr[k].fb == m->FrameBufferBase; if (same) continue;
        if (i) { uint32_t black = 0; scr[i].g->Blt(scr[i].g, &black, 0, 0, 0, 0, 0, q->HorizontalResolution, q->VerticalResolution, 0); }
        b->scr[b->scrs++] = (struct bootscr){ m->FrameBufferBase, q->PixelsPerScanLine * 4, q->PixelFormat == 0, (uint16_t)q->HorizontalResolution, (uint16_t)q->VerticalResolution, (uint16_t)scr[i].w, (uint16_t)scr[i].h };
    }
}
// For the report: everything there is to draw on, and whether the board still pretends to be an old one. That mode tends to offer small pictures only.
static void list_all(struct bootmore *b) {
    static EFI_GUID CSM = { 0xdb9a1e3d, 0x45cb, 0x4abb, { 0x85, 0x3b, 0xe5, 0x38, 0x7f, 0xdb, 0x2e, 0x2d } }; void *p = 0; b->csm = BS->LocateProtocol(&CSM, 0, &p) == EFI_SUCCESS;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *g = 0; UINTN n = 0; EFI_HANDLE *h = 0; if (BS->LocateHandleBuffer(2, &GOP_GUID, 0, &n, &h) != EFI_SUCCESS) return;
    for (UINTN i = 0; i < n && i < 8; i++) {
        if (BS->HandleProtocol(h[i], &GOP_GUID, (void **)&g) != EFI_SUCCESS || !g || !g->Mode || !g->Mode->Info) continue;
        struct bootgop *o = &b->all[i]; EFI_GOP_MODE_INFO *q = g->Mode->Info; void *e = 0; o->fb = g->Mode->FrameBufferBase; o->modes = (uint16_t)g->Mode->MaxMode; o->w = (uint16_t)q->HorizontalResolution; o->h = (uint16_t)q->VerticalResolution; o->fmt = (uint8_t)q->PixelFormat;
        for (int k = 0; k < 2; k++) if (BS->HandleProtocol(h[i], &EDID[k], &e) == EFI_SUCCESS && e) o->edid |= (uint8_t)(1 << k | (((struct edid *)e)->n >= 128 ? 4 << k : 0));
        for (uint32_t m = 0; m < g->Mode->MaxMode; m++) { UINTN z = 0; if (g->QueryMode(g, m, &z, &q) == EFI_SUCCESS && q && q->HorizontalResolution * q->VerticalResolution > (uint32_t)o->topw * o->toph) { o->topw = (uint16_t)q->HorizontalResolution; o->toph = (uint16_t)q->VerticalResolution; } }
    }
}
// ---- the graphics card's own picture driver. A PC that starts the old way (CSM) never runs it and only has small pictures to offer. But it's right there on the card
struct pio {
    void *poll[2]; EFI_STATUS (EFIAPI *mem)(struct pio *, int, uint8_t, uint64_t, UINTN, void *); void *memw, *io[2]; EFI_STATUS (EFIAPI *cfg)(struct pio *, int, uint32_t, UINTN, void *);
    void *cfgw, *copy, *map, *unmap, *alloc, *drop, *flush, *where, *attr, *bar, *setbar; uint64_t romn; const uint8_t *rom;
};
struct unpack { EFI_STATUS (EFIAPI *info)(struct unpack *, const void *, uint32_t, uint32_t *, uint32_t *), (EFIAPI *go)(struct unpack *, const void *, uint32_t, void *, uint32_t, void *, uint32_t); };
static uint32_t le16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
// A card's memory holds several programs, one after the other. Ours is the one for UEFI on this kind of CPU
static const uint8_t *drv_in(const uint8_t *r, uint64_t n, uint32_t *len, int *packed) {
    for (uint64_t at = 0; at + 0x1C <= n && r[at] == 0x55 && r[at + 1] == 0xAA;) {
        const uint8_t *h = r + at; uint64_t p = at + le16(h + 0x18); if (p + 0x18 > n || le32(r + p) != 0x52494350) return 0; uint64_t l = le16(r + p + 0x10) * 512ull; if (!l || at + l > n) return 0;
        uint32_t off = le16(h + 0x16), z = le16(h + 2) * 512, how = le16(h + 0xC); if (r[p + 0x14] == 3 && le32(h + 4) == 0xEF1 && le16(h + 0xA) == 0x8664 && how < 2 && off < z && z <= l) { *len = z - off; *packed = (int)how; return h + off; }
        if (r[p + 0x15] & 0x80) return 0; at += l;
    }
    return 0;
}
static const uint8_t *drv_of(struct pio *c, uint32_t *len, int *packed) {
    const uint8_t *d = 0; if (c->rom && c->romn && (d = drv_in(c->rom, c->romn, len, packed))) return d;
    uint16_t v = 0; c->cfg(c, 1, 0, 1, &v); if (v != 0x10DE) return 0;          // NVIDIA's cards show it in their registers as well, for when the firmware didn't keep a copy
    UINTN n = 0x80000; uint8_t *r = (void *)borrow(n / PAGE); if (!r || c->mem(c, 2, 0, 0x300000, n / 4, r) != EFI_SUCCESS) return 0;
    for (UINTN i = 0; i + 0x200 <= n; i += 0x200) if (r[i] == 0x55 && r[i + 1] == 0xAA && (d = drv_in(r + i, n - i, len, packed))) return d;
    return 0;
}
static uint32_t widest(void) { uint32_t top = 0; for (int i = 0; i < nscr; i++) for (uint32_t m = 0; m < scr[i].g->Mode->MaxMode; m++) { EFI_GOP_MODE_INFO *q = 0; UINTN z = 0; if (scr[i].g->QueryMode(scr[i].g, m, &z, &q) == EFI_SUCCESS && q && q->PixelFormat < 2 && q->HorizontalResolution > top) top = q->HorizontalResolution; } return top; }
static EFI_GRAPHICS_OUTPUT_PROTOCOL *again(struct bootmore *b, int all) { nscr = 0; b->said = 0; return find_screen(b, all); }
// 1: there's a better picture now. 0: everything is how it was
static int card_driver(struct bootmore *b, int all) {
    static EFI_GUID PIO = { 0x4cf5b200, 0x68b8, 0x4ca5, { 0x9e, 0xec, 0xb2, 0x3e, 0x3f, 0x50, 0x02, 0x9a } }, UNP = { 0xd8117cfe, 0x94a6, 0x11d4, { 0x9a, 0x3a, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } }, PATH = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
    UINTN n = 0; EFI_HANDLE *h = 0; uint32_t had = widest(); if (BS->LocateHandleBuffer(2, &PIO, 0, &n, &h) != EFI_SUCCESS) return 0;
    for (UINTN i = 0; i < n; i++) {
        struct pio *c = 0; uint8_t cls = 0; if (BS->HandleProtocol(h[i], &PIO, (void **)&c) != EFI_SUCCESS || !c || c->cfg(c, 0, 0xB, 1, &cls) != EFI_SUCCESS || cls != 3) continue;
        uint32_t len = 0, room = 0, desk = 0; int packed = 0; const uint8_t *d = drv_of(c, &len, &packed); if (!d) continue;
        if (packed) { struct unpack *u = 0; void *o = 0, *t = 0; if (BS->LocateProtocol(&UNP, 0, (void **)&u) != EFI_SUCCESS || u->info(u, d, len, &room, &desk) != EFI_SUCCESS || BS->AllocatePool(EfiBootServicesData, room, &o) != EFI_SUCCESS || BS->AllocatePool(EfiBootServicesData, desk, &t) != EFI_SUCCESS || u->go(u, d, len, o, room, t, desk) != EFI_SUCCESS) continue; d = o; len = room; }
        void *path = 0; EFI_HANDLE im = 0, with[2] = { 0, 0 }; BS->HandleProtocol(h[i], &PATH, &path); if (BS->LoadImage(0, Me, path, (void *)d, len, &im) != EFI_SUCCESS || !im) continue;
        if (BS->StartImage(im, 0, 0) != EFI_SUCCESS) continue;
        with[0] = im; BS->DisconnectController(h[i], 0, 0); BS->ConnectController(h[i], with, 0, 1); if (again(b, all) && widest() > had) return 1;
        BS->DisconnectController(h[i], 0, 0); BS->UnloadImage(im); BS->ConnectController(h[i], 0, 0, 1);       // no better. The old one gets its place back
        if (!again(b, all) || widest() < had) RT->ResetSystem(0, 0, 0, 0);         // it doesn't want to go. Starting over helps, and then it isn't asked again
    }
    return 0;
}
// Only when somebody asked for it, and never twice if it went wrong. \thunder\cardrom says how it stands: t try it, x trying, k it's good, n no use
static void card_try(EFI_FILE_PROTOCOL *root, struct bootmore *b, char *cmd) {
    EFI_FILE_PROTOCOL *t = 0; char c = 0, s = 'x'; UINTN n = 1; if (root->Open(root, &t, u"\\thunder\\cardrom", 3, 0) != EFI_SUCCESS) return; if (t->Read(t, &n, &c) != EFI_SUCCESS || n != 1) c = 0;
    if (c == 'n') append(cmd, " cardrom=none");
    if (c == 'x') { append(cmd, " cardrom=failed"); s = 'n'; if (t->SetPosition(t, 0) == EFI_SUCCESS) { t->Write(t, &n, &s); t->Flush(t); } s = 'x'; n = 1; }       // said once is enough
    if ((c == 't' || c == 'k') && (widest() < 1600 || has_word(cmd, "cardrom")) && t->SetPosition(t, 0) == EFI_SUCCESS && t->Write(t, &n, &s) == EFI_SUCCESS && n == 1 && t->Flush(t) == EFI_SUCCESS) {
        BS->SetWatchdogTimer(60, 0, 0, 0); int ok = card_driver(b, has_word(cmd, "heads=2")); BS->SetWatchdogTimer(0, 0, 0, 0);      // if it hangs, the PC starts over by itself and we know better
        append(cmd, !ok ? " cardrom=none" : c == 'k' ? " cardrom=kept" : " cardrom=ok"); s = ok ? c == 'k' ? 'k' : 'x' : 'n'; t->SetPosition(t, 0); t->Write(t, &n, &s); t->Flush(t);
    }
    t->Close(t);
}
static uint8_t mm[131072];

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    uint64_t began = tsc(); BS = st->BootServices; Out = st->ConOut; In = st->ConIn; RT = st->RuntimeServices; Me = image;
    uint64_t bipg = alloc_pages(6); if (!bipg) die("no memory");
    zero((void *)bipg, 6 * PAGE);
    struct bootinfo *bi = (void *)bipg; struct bootext *x = (void *)(bipg + 512); struct bootmore *more = (void *)(x + 1); struct e820 *e = (void *)(bipg + PAGE);

    EFI_LOADED_IMAGE_PROTOCOL *li = 0; EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = 0; EFI_FILE_PROTOCOL *root = 0, *f = 0;
    BS->HandleProtocol(image, &LIP_GUID, (void **)&li); Disk = li->DeviceHandle; BS->HandleProtocol(Disk, &SFS_GUID, (void **)&fs);
    if (!fs || fs->OpenVolume(fs, &root) != EFI_SUCCESS) die("can't read its own disk");
    if (root->Open(root, &f, u"\\thunder\\cmdline", 1, 0) == EFI_SUCCESS) { UINTN n = 250; f->Read(f, &n, x->cmd); f->Close(f); for (int i = 0; i < 251; i++) if (x->cmd[i] == '\n' || x->cmd[i] == '\r') x->cmd[i] = 0; }

    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = find_screen(more, has_word(x->cmd, "heads=2")); if (!gop) die("this machine has no display it can use");
    card_try(root, more, x->cmd); gop = scr[0].g;
    for (int i = nscr; i-- > 0;) pick_mode(scr[i].g, scr[i].w, scr[i].h, i ? "" : x->cmd); if (gop->Mode->Info->PixelFormat > 1) die("the display has no plain framebuffer");
    sizes(gop, more); others(more); list_all(more); EFI_GOP_MODE_INFO *gi = gop->Mode->Info; W = (int)gi->HorizontalResolution; H = (int)gi->VerticalResolution; Z = H >= 1800 ? 2 : 1;
    UINTN most = (UINTN)(W * LET_H * Z), b2 = (UINTN)(H / 9 * 2) * (UINTN)(H / 9 * 2); px = (void *)borrow(((most > b2 ? most : b2) * 4 + PAGE - 1) / PAGE); if (!px) die("no memory for the picture");
    if (Out->EnableCursor) Out->EnableCursor(Out, 0);
    G = gop; int live = x->cmd[0] == 'l' && x->cmd[1] == 'i' && x->cmd[2] == 'v'; EFI_FILE_PROTOCOL *iso = 0; calm();
    if (live) {
        if (root->Open(root, &f, u"\\thunder\\made", 1, 0) == EFI_SUCCESS) { UINTN n = 14; f->Read(f, &n, made); f->Close(f); }
        iso = find_iso(Disk); way("ThunderOS", ""); if (has_word(x->cmd, "keep")) { way("As a guest, nothing is kept", "guest"); way("Rescue, when something is wrong", "rescue"); } else way("From memory, so the stick can come out", "toram"); if (iso) way("The older version on this stick", "older");
    } else {
        read_ways(root); if (!nways) way("ThunderOS", ""); static CHAR16 p[128];
        for (int i = 0; i < nways; i++) if (is_efi(ways[i].what) && !has(ways[i].what, p)) { for (int k = i--; k + 1 < nways; k++) ways[k] = ways[k + 1]; nways--; }      // it's gone since
    }
    way("Safe mode, without Wi-Fi and power saving", "safe nowifi"); way("Show what the kernel is doing", "verbose"); way("Text console, no desktop", "nodesktop shell=tty0");
    const char *what; while (is_efi(what = pick(live))) { hand_over(what); calm(); middle(under(), "That one didn't start.", WHITE); BS->Stall(2000000); }
    if (what[0] == 'o' && what[1] == 'l') iso = 0; else if (*what) { append(x->cmd, " "); append(x->cmd, what); }
    calm(); if (mon_w) { append(x->cmd, " screen="); number(x->cmd, mon_w); append(x->cmd, "x"); number(x->cmd, mon_h); }

    uint64_t room = 4096 * PAGE, kern = borrow(4096), total = 0; if (!kern) die("no memory for the kernel");
    if (iso) { if ((total = iso_kernel(iso, kern, room))) { append(x->cmd, " iso="); append(x->cmd, made); } else { middle(under(), "The new thunderos.iso on this stick is damaged. Starting the old one.", WHITE); BS->Stall(3000000); } }
    static char was[256]; memcpy(was, x->cmd, 256); if (!total && !live && what[0] != 'r' && (f = newer(root, x->cmd)) && !(total = load(f, kern, room))) { memcpy(x->cmd, was, 256); append(x->cmd, " update=failed"); }
    if (!total && root->Open(root, &f, u"\\thunder\\kernel.bin", 1, 0) != EFI_SUCCESS) die("the kernel is missing");
    if (!total && !(total = load(f, kern, room))) die("the kernel can't be read");

    // Page tables the way boot.asm wants them: low 4 GB three times over, everything else one to one.
    uint64_t t = alloc_pages(8); if (!t) die("no memory");
    zero((void *)t, 8 * PAGE); uint64_t *p4 = (void *)t, *pi = p4 + 512, *pd = p4 + 1024, *pk = p4 + 1536, *d0 = p4 + 2048;
    p4[0] = (uint64_t)pi | 3; p4[256] = (uint64_t)pd | 3; p4[511] = (uint64_t)pk | 3;
    for (uint64_t i = 0; i < 4; i++) pi[i] = pd[i] = ((uint64_t)d0 + i * PAGE) | 3;
    if (cpu_has_1g_pages()) for (uint64_t i = 4; i < 512; i++) pi[i] = i << 30 | 0x83;
    else { uint64_t sp; __asm__ volatile("mov %%rsp, %0" : "=r"(sp)); map_gig(pi, (uint64_t)li->ImageBase); map_gig(pi, sp); }
    pk[510] = (uint64_t)d0 | 3; for (uint64_t i = 0; i < 2048; i++) d0[i] = i * 0x200000 | 0x83;

    bi->fb_addr = gop->Mode->FrameBufferBase; bi->fb_width = gi->HorizontalResolution; bi->fb_height = gi->VerticalResolution; bi->fb_pitch = gi->PixelsPerScanLine * 4; bi->fb_bpp = 32;
    bi->e820_addr = (uint32_t)(uint64_t)e; bi->boot_flags = BOOT_UEFI | BOOT_EXT; bi->boot_drive = (uint32_t)(uint64_t)x;
    x->rtmark = RT_MARK; x->rt = (uint64_t)RT; x->magic = EXT_MAGIC; x->rgb = gi->PixelFormat == 0; more->magic = MORE_MAGIC; more->t0 = began; more->t1 = tsc();
    static EFI_GUID A2 = { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } }, A1 = { 0xeb9d2d30, 0x2d88, 0x11d3, { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } };
    for (UINTN i = 0; i < st->ntab; i++) if (same(&st->tab[i].id, &A2) || (same(&st->tab[i].id, &A1) && !x->rsdp)) x->rsdp = (uint64_t)st->tab[i].at;
    static EFI_GUID S2 = { 0xeb9d2d31, 0x2d88, 0x11d3, { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } }, S3 = { 0xf2fd1544, 0x9794, 0x4a2c, { 0x99, 0x2e, 0xe5, 0xbb, 0xcf, 0x20, 0xe3, 0x94 } };       // who made this PC
    for (UINTN i = 0; i < st->ntab; i++) { if (same(&st->tab[i].id, &S2)) more->smbios = (uint64_t)st->tab[i].at; if (same(&st->tab[i].id, &S3)) more->smbios3 = (uint64_t)st->tab[i].at; }
    more->tables = 1;

    for (int go = 0;; go++) {
        UINTN sz = sizeof mm, key = 0, ds = 0; uint32_t dv = 0; int n = 0; if (go == 8) die("the firmware won't let go");
        if (BS->GetMemoryMap(&sz, (void *)mm, &key, &ds, &dv) != EFI_SUCCESS) continue;
        if (BS->ExitBootServices(image, key) != EFI_SUCCESS) continue;
        // Boot services memory is ours now. Join neighbours up, some firmware hands over hundreds of crumbs.
        for (UINTN o = 0; o + ds <= sz; o += ds) {
            EFI_MEMORY_DESCRIPTOR *m = (void *)(mm + o); uint32_t ty = m->Type == 7 || m->Type == 3 || m->Type == 4 ? 1 : 2;
            if (n && e[n - 1].type == ty && e[n - 1].base + e[n - 1].len == m->PhysicalStart) { e[n - 1].len += m->NumberOfPages * PAGE; continue; }
            if (n < 128) { e[n].base = m->PhysicalStart; e[n].len = m->NumberOfPages * PAGE; e[n].type = ty; e[n].acpi = 1; n++; }
        }
        bi->e820_count = (uint32_t)n; break;
    }
    __asm__ volatile("cli; mov %0, %%cr3; mov %1, %%rsi; mov %2, %%rdi; mov %3, %%rcx; rep movsb; mov %4, %%rdi; mov %2, %%rax; jmp *%%rax" :: "r"(t), "r"(kern), "r"(KERNEL_PHYS), "r"(total), "r"(bipg) : "rax", "rcx", "rsi", "rdi", "memory");
    for (;;) {}
}
