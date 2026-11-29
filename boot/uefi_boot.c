#include <stdint.h>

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
    void *Blt;
    EFI_GOP_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

typedef struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (EFIAPI *Open)(struct EFI_FILE_PROTOCOL *, struct EFI_FILE_PROTOCOL **, CHAR16 *, uint64_t, uint64_t);
    EFI_STATUS (EFIAPI *Close)(struct EFI_FILE_PROTOCOL *);
    void *Delete;
    EFI_STATUS (EFIAPI *Read)(struct EFI_FILE_PROTOCOL *, UINTN *, void *);
    void *Write;
    EFI_STATUS (EFIAPI *GetPosition)(struct EFI_FILE_PROTOCOL *, uint64_t *);
    EFI_STATUS (EFIAPI *SetPosition)(struct EFI_FILE_PROTOCOL *, uint64_t);
    void *GetInfo, *SetInfo, *Flush;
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
    void *LoadImage, *StartImage, *Exit, *UnloadImage;
    EFI_STATUS (EFIAPI *ExitBootServices)(EFI_HANDLE, UINTN);
    void *GetNextMonotonicCount;
    EFI_STATUS (EFIAPI *Stall)(UINTN microseconds);
    void *SetWatchdogTimer;
    void *ConnectController, *DisconnectController;
    void *OpenProtocol, *CloseProtocol, *OpenProtocolInformation;
    void *ProtocolsPerHandle, *LocateHandleBuffer;
    EFI_STATUS (EFIAPI *LocateProtocol)(EFI_GUID *, void *, void **);
} EFI_BOOT_SERVICES;

typedef struct {
    char hdr[24];
    CHAR16 *FirmwareVendor; uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle; EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn;
    EFI_HANDLE ConsoleOutHandle; EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle; void *StdErr;
    void *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
} EFI_SYSTEM_TABLE;

#define AllocateAnyPages   0
#define AllocateMaxAddress 1
#define AllocateAddress    2
#define EfiLoaderData      2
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

#define BOOT_SAFE      0x00000001u
#define BOOT_RECOVERY  0x00000002u
#define BOOT_FSCK      0x00000004u
#define BOOT_UEFI      0x00000008u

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
static void printhex(uint64_t v) {
    CHAR16 buf[20]; const char *h = "0123456789abcdef";
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; i++) buf[2 + i] = (CHAR16)h[(v >> ((15 - i) * 4)) & 0xF];
    buf[18] = 0; Out->OutputString(Out, buf);
}

#define MENU_SECONDS 5

#ifndef BOLT_TV
static uint32_t boot_menu(void) {
    print("\n  ==== BoltOS boot menu ====\n"
          "   1) BoltOS            (normal)\n"
          "   2) Safe mode         (no desktop, no network)\n"
          "   3) Recovery shell    (safe + read-only filesystem)\n"
          "   4) BoltOS + fsck     (check the filesystem first)\n");
    if (!In) return 0;

    for (int s = MENU_SECONDS; s > 0; s--) {
        char line[48];
        int i = 0;
        line[i++] = '\r'; line[i++] = ' '; line[i++] = ' ';
        const char *t = "starting entry 1 in ";
        while (*t) line[i++] = *t++;
        line[i++] = (char)('0' + s);
        t = "s ... ";
        while (*t) line[i++] = *t++;
        line[i] = 0;
        print(line);

        for (int tenth = 0; tenth < 10; tenth++) {
            EFI_INPUT_KEY k;
            if (In->ReadKeyStroke(In, &k) == EFI_SUCCESS) {
                switch (k.UnicodeChar) {
                case '2': print("\n  -> SAFE MODE\n");      return BOOT_SAFE;
                case '3': print("\n  -> RECOVERY SHELL\n"); return BOOT_SAFE | BOOT_RECOVERY;
                case '4': print("\n  -> normal boot + fsck\n"); return BOOT_FSCK;
                default:  print("\n  -> normal boot\n");    return 0;
                }
            }
            BS->Stall(100000);
        }
    }
    print("\n  -> normal boot\n");
    return 0;
}
#endif

#define LOADER_MAX_ADDR 0xFFFFFFFFull

static uint64_t alloc_pages(UINTN n) {
    uint64_t addr = LOADER_MAX_ADDR;
    if (BS->AllocatePages(AllocateMaxAddress, EfiLoaderData, n, &addr) != EFI_SUCCESS) return 0;
    return addr;
}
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

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    BS  = st->BootServices;
    Out = st->ConOut;
    In  = st->ConIn;
    print("BoltOS UEFI loader\n");

#ifdef BOLT_TV
    uint32_t bootsel = BOOT_UEFI;
#else
    uint32_t bootsel = boot_menu() | BOOT_UEFI;
#endif

    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = 0;
    if (BS->LocateProtocol(&GOP_GUID, 0, (void **)&gop) != EFI_SUCCESS || !gop) {
        print("no GOP\n"); for (;;) {}
    }
#ifdef BOLT_TV
    for (uint32_t m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GOP_MODE_INFO *qi = 0;
        UINTN qsz = 0;
        if (gop->QueryMode(gop, m, &qsz, &qi) != EFI_SUCCESS || !qi) continue;
        if (qi->HorizontalResolution == 1920 && qi->VerticalResolution == 1080 &&
            qi->PixelFormat < 2) {
            if (m != gop->Mode->Mode) gop->SetMode(gop, m);
            break;
        }
    }
#endif
    EFI_GOP_MODE_INFO *gi = gop->Mode->Info;
    uint64_t fb   = gop->Mode->FrameBufferBase;
    uint32_t fw   = gi->HorizontalResolution;
    uint32_t fh   = gi->VerticalResolution;
    uint32_t fpps = gi->PixelsPerScanLine;
    print("GOP "); printhex(fw); print(" x "); printhex(fh); print(" fb="); printhex(fb); print("\n");

    EFI_LOADED_IMAGE_PROTOCOL *li = 0;
    BS->HandleProtocol(image, &LIP_GUID, (void **)&li);
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fsp = 0;
    BS->HandleProtocol(li->DeviceHandle, &SFS_GUID, (void **)&fsp);
    EFI_FILE_PROTOCOL *root = 0, *kf = 0;
    fsp->OpenVolume(fsp, &root);
    static CHAR16 *knames[] = { u"kernel.bin", u"\\EFI\\BOLTOS\\kernel.bin",
                                u"\\EFI\\BOOT\\kernel.bin", u"\\boltos\\kernel.bin" };
    for (unsigned i = 0; i < sizeof(knames) / sizeof(knames[0]); i++) {
        if (root->Open(root, &kf, knames[i], 1, 0) == EFI_SUCCESS) break;
        kf = 0;
    }
    if (!kf) { print("kernel.bin not found on the boot volume\n"); for (;;) {} }

#ifdef BOLT_TV
    uint64_t scratch = alloc_pages(40960);
#else
    uint64_t scratch = alloc_pages(8192);
#endif
    if (!scratch) { print("scratch alloc failed\n"); for (;;) {} }
    uint8_t *dst = (uint8_t *)scratch;
    UINTN total = 0;
    for (;;) {
        UINTN chunk = 0x100000;
        if (kf->Read(kf, &chunk, dst + total) != EFI_SUCCESS) break;
        total += chunk;
        if (chunk == 0) break;
    }
    kf->Close(kf);
    print("kernel loaded: "); printhex(total); print(" bytes\n");

    uint64_t tbl = alloc_pages(8);
    if (!tbl) { print("page-table alloc failed\n"); for (;;) {} }
    zero((void *)tbl, 8 * PAGE);
    uint64_t pml4   = tbl;
    uint64_t pdpt_i = tbl + 1 * PAGE;
    uint64_t pdpt_d = tbl + 2 * PAGE;
    uint64_t pdpt_k = tbl + 3 * PAGE;
    uint64_t pd0    = tbl + 4 * PAGE;

    uint64_t *PML4   = (uint64_t *)pml4;
    uint64_t *PDPT_I = (uint64_t *)pdpt_i;
    uint64_t *PDPT_D = (uint64_t *)pdpt_d;
    uint64_t *PDPT_K = (uint64_t *)pdpt_k;
    PML4[0]   = pdpt_i | 3;
    PML4[256] = pdpt_d | 3;
    PML4[511] = pdpt_k | 3;
    for (int i = 0; i < 4; i++) {
        PDPT_I[i] = (pd0 + (uint64_t)i * PAGE) | 3;
        PDPT_D[i] = (pd0 + (uint64_t)i * PAGE) | 3;
    }

    if (cpu_has_1g_pages()) {
        for (uint64_t i = 4; i < 512; i++)
            PDPT_I[i] = (i << 30) | 0x83;
    } else {
        uint64_t rsp;
        __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));
        map_gig(PDPT_I, (uint64_t)li->ImageBase);
        map_gig(PDPT_I, rsp);
    }
    PDPT_K[510] = pd0 | 3;
    uint64_t *PD = (uint64_t *)pd0;
    for (uint64_t i = 0; i < 2048; i++) PD[i] = (i * 0x200000ull) | 0x83;

    uint64_t bipg = alloc_pages(4);
    if (!bipg) { print("bootinfo alloc failed\n"); for (;;) {} }
    zero((void *)bipg, 4 * PAGE);
    struct bootinfo *bi = (struct bootinfo *)bipg;
    struct e820 *e820 = (struct e820 *)(bipg + PAGE);
    bi->fb_addr   = fb;
    bi->fb_width  = fw;
    bi->fb_height = fh;
    bi->fb_pitch  = fpps * 4;
    bi->fb_bpp    = 32;
    bi->e820_addr = (uint32_t)(bipg + PAGE);
    bi->boot_flags = bootsel;
    bi->boot_drive = 0xFF;

    static uint8_t mmbuf[65536];
    UINTN mmsize = sizeof(mmbuf), mapkey = 0, descsz = 0; uint32_t descver = 0;
    if (BS->GetMemoryMap(&mmsize, (EFI_MEMORY_DESCRIPTOR *)mmbuf, &mapkey, &descsz, &descver) != EFI_SUCCESS) {
        print("GetMemoryMap failed\n"); for (;;) {}
    }
    int ne = 0;
    const int ne_max = (int)(3 * PAGE / sizeof(struct e820));
    for (UINTN off = 0; off + descsz <= mmsize && ne < ne_max; off += descsz) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)(mmbuf + off);
        uint32_t type = (d->Type == EfiConventionalMemory) ? 1 : 2;
        e820[ne].base = d->PhysicalStart;
        e820[ne].len  = d->NumberOfPages * PAGE;
        e820[ne].type = type;
        e820[ne].acpi = 1;
        ne++;
    }
    bi->e820_count = (uint32_t)ne;

    mmsize = sizeof(mmbuf);
    BS->GetMemoryMap(&mmsize, (EFI_MEMORY_DESCRIPTOR *)mmbuf, &mapkey, &descsz, &descver);
    if (BS->ExitBootServices(image, mapkey) != EFI_SUCCESS) {
        mmsize = sizeof(mmbuf);
        BS->GetMemoryMap(&mmsize, (EFI_MEMORY_DESCRIPTOR *)mmbuf, &mapkey, &descsz, &descver);
        if (BS->ExitBootServices(image, mapkey) != EFI_SUCCESS) {
            print("ExitBootServices refused twice; stopping\n");
            for (;;) {}
        }
    }

    __asm__ volatile(
        "mov %0, %%cr3\n"
        "mov %1, %%rsi\n"
        "mov %2, %%rdi\n"
        "mov %3, %%rcx\n"
        "rep movsb\n"
        "mov %4, %%rdi\n"
        "mov %2, %%rax\n"
        "jmp *%%rax\n"
        :: "r"(pml4), "r"(scratch), "r"(KERNEL_PHYS), "r"(total), "r"(bipg)
        : "rax", "rcx", "rsi", "rdi", "memory");

    for (;;) {}
    return EFI_SUCCESS;
}
