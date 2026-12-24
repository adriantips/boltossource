// Everything Settings can change, by the name people would look for. Settings and the menu both search this. page, name, more words
static const struct { const char *page, *name, *more; } finds[] = {
    { "net", N_("Wi-Fi"), "wifi wireless wlan internet network" }, { "net", N_("Network"), "internet ethernet cable ip address dns gateway" }, { "net", N_("VPN"), "wireguard proton tunnel kill switch" },
    { "look", N_("Dark or light"), "theme mode style colour color appearance" }, { "look", N_("Accent colour"), "color highlight" }, { "look", N_("Wallpaper"), "background picture desktop" }, { "look", N_("Processor and memory on the panel"), "cpu ram stats taskbar" },
    { "display", N_("Resolution"), "screen monitor pixels" }, { "display", N_("Size of everything"), "scale scaling zoom dpi big small 4k" },
    { "sound", N_("Volume"), "loud quiet audio" }, { "sound", N_("Output"), "speakers headphones audio" }, { "sound", N_("Microphone"), "input audio record" },
    { "notify", N_("Do not disturb"), "notifications quiet silence" }, { "notify", N_("Notifications"), "popup messages" },
    { "input", N_("Keyboard layout"), "language keys qwerty" }, { "input", N_("Key repeat"), "hold delay speed" }, { "input", N_("Pointer speed"), "mouse sensitivity fast slow" }, { "input", N_("Natural scrolling"), "wheel direction reverse" }, { "input", N_("Left-handed"), "mouse buttons swap" }, { "input", N_("Typing Chinese, Japanese or Korean"), "ime pinyin mozc hangul fcitx input method" }, { "input", N_("Shortcuts"), "keys hotkeys" },
    { "power", N_("Turn the screen dark"), "blank sleep idle display off" }, { "power", N_("Lock the screen"), "password idle auto lock" }, { "power", N_("Speed"), "cpu performance quiet fan mode" }, { "power", N_("Windows"), "restart start boot dual other system" }, { "power", N_("The PC's own settings"), "bios uefi firmware setup boot restart" },
    { "storage", N_("What's on the disk"), "space free full storage" }, { "storage", N_("Clean up"), "cache trash space free" }, { "storage", N_("USB sticks"), "eject drive external" },
    { "updates", N_("Updates"), "upgrade version new" },
    { "apps", N_("Web browser"), "default open links" }, { "apps", N_("Default apps"), "open with music pictures video mail" },
    { "time", N_("Language"), "translation locale" }, { "time", N_("Time zone"), "clock region city" }, { "time", N_("Date and time"), "clock automatic windows" },
    { "user", N_("Password"), "change sign in login" }, { "user", N_("Sign in automatically"), "autologin password" }, { "user", N_("Other people"), "accounts users family add remove" },
    { "print", N_("Printers"), "print paper cups" },
    { "access", N_("Text size"), "font big large small" }, { "access", N_("Big pointer"), "cursor mouse size" }, { "access", N_("Sticky keys"), "keyboard shift ctrl" }, { "access", N_("High contrast"), "see visible" },
    { "opsec", N_("Opsec"), "privacy trackers tor i2p hidden private" },
    { "about", N_("About this computer"), "version memory processor name hardware" }, { "about", N_("Monitor"), "task manager processes cpu kill end" } };
// These need something from the kernel, and not every kernel or PC has it
static inline int findable(unsigned i) {
    static const char *const need[][3] = { { "Wi-Fi", "wifi", "" }, { "Speed", "power", "" }, { "Windows", "bootlist", "Windows" }, { "The PC's own settings", "bootlist", "" }, { "USB sticks", "eject", "" } };
    for (unsigned k = 0; k < G_N_ELEMENTS(need); k++) if (!strcmp(need[k][0], finds[i].name)) { char *t = th_kern(need[k][1]); int r = t && strstr(t, need[k][2]); g_free(t); return r; } return 1;
}
