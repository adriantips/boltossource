#include <stdint.h>
#include "commands.h"
#include "kprintf.h"
#include "string.h"

typedef struct { const char *name, *usage, *body; } manpage_t;

static const manpage_t MAN[] = {

{ "ls", "ls [-l] [PATH]",
  "Lists PATH, or the working directory. -l adds each entry's mode string,\n"
  "owner and size -- which is how you see what chmod and chown did." },
{ "tree", "tree [PATH]",
  "The whole subtree under PATH, indented. Useful before an `rm -r` you are\n"
  "not completely sure about." },
{ "cd", "cd [PATH]",
  "Change the working directory. With no argument, goes to /.\n"
  "`..` is the parent, as everywhere." },
{ "pwd", "pwd",
  "Print the working directory as an absolute path." },
{ "mkdir", "mkdir PATH",
  "Create a directory. The parent must exist." },
{ "rm", "rm [-r] PATH",
  "Remove a file. -r removes a directory and everything under it, and does\n"
  "not ask twice -- `trash` is the one that can be undone." },
{ "cp", "cp SRC DST",
  "Copy a file. DST may be a new name or an existing directory." },
{ "mv", "mv SRC DST",
  "Move or rename. Within one filesystem this relinks the node rather than\n"
  "copying it, so it costs nothing however large the file is." },
{ "find", "find [DIR] PATTERN",
  "Search DIR (default working directory) for names containing PATTERN, printing\n"
  "the full path of each." },
{ "touch", "touch PATH",
  "Create an empty file, or update the modification time of an existing one." },
{ "write", "write [-a] FILE TEXT...",
  "Write TEXT into FILE, replacing what was there. -a appends instead, which\n"
  "is how a file is built up a line at a time from the shell. Quote the text\n"
  "if it contains spaces or a semicolon." },
{ "edit", "edit FILE",
  "A full-screen editor: arrows, Home/End and PgUp/PgDn move; ^S saves,\n"
  "^K cuts a line, ^X exits and offers to save. It draws with ANSI escapes,\n"
  "so it works over serial and SSH as well as on the framebuffer." },
{ "trash", "trash FILE",
  "Move a file to the trash instead of deleting it. `recover` brings it back\n"
  "to where it came from." },
{ "recover", "recover [NAME]",
  "List the trash, or restore NAME to its original path." },
{ "chmod", "chmod MODE PATH",
  "Set the permission bits, in the octal everybody knows: 644 is owner-write\n"
  "and world-read, 755 adds execute. Only the owner (or root) may." },
{ "chown", "chown USER PATH...",
  "Change a file's owner. Only root may give a file away." },

{ "cat", "cat FILE...",
  "Print files, in order. For anything binary, use `hex`." },
{ "head", "head [-N] FILE",
  "The first N lines (default 10)." },
{ "tail", "tail [-N] FILE",
  "The last N lines (default 10)." },
{ "hex", "hex FILE",
  "A hex + ASCII dump. The first thing to reach for when a file is not what\n"
  "you expected it to be." },
{ "meta", "meta PATH",
  "Name, absolute path, type, size, modification time and permissions." },
{ "diff", "diff A B",
  "Compare two files line by line and print the lines that differ. For a\n"
  "diff that understands inserted lines, use `vcs diff` inside a repository." },
{ "grep", "grep PATTERN FILE",
  "Print the lines of FILE containing PATTERN, with line numbers. Plain\n"
  "substring matching, not a regular expression." },
{ "checksum", "checksum FILE",
  "The file's FNV-1a 64-bit hash, in hex. Enough to tell whether two copies\n"
  "are the same file; not a signature." },
{ "preview", "preview FILE",
  "A short look at a file: the first lines if it is text, a summary if not." },
{ "count", "count FILE",
  "Lines, words and characters." },

{ "sysinfo", "sysinfo",
  "One screen of everything: CPU, memory, disks, filesystem, network and\n"
  "uptime. The place to start when something is wrong." },
{ "cpuinfo", "cpuinfo",
  "Vendor, brand string, family/model/stepping and the CPUID feature bits\n"
  "the kernel cares about." },
{ "meminfo", "meminfo",
  "Physical frames used and free, and what the filesystem is holding." },
{ "mem", "mem",
  "The same report as `meminfo`." },
{ "diskinfo", "diskinfo",
    "Every block device with its transport, size and model, and which one the\n"
    "filesystem is persisted to. READ-ONLY means changes stay in RAM, because\n"
    "of recovery mode or a storage failure. Unknown disks need `install`." },
{ "sync", "sync",
  "Commit the filesystem to disk now. Mutations already autosave; this is\n"
  "for when you are about to do something that might not end tidily." },
{ "fsck", "fsck [-r]",
    "Check the persisted image: both superblocks, the generation counters and\n"
    "the checksum, record bounds, parent directories and names. -r rewrites\n"
    "the image from the live tree to repair it. Runs automatically after an\n"
    "unclean shutdown. A failed mount protects the disk: -r and sync are then\n"
    "disabled so that seed files cannot overwrite the original image." },
{ "poweroff", "poweroff",
  "Commit the filesystem, mark the image clean, then power off through ACPI\n"
  "S5. Use this rather than closing the window: an image left dirty costs the\n"
  "next boot a full check." },
{ "reboot", "reboot",
  "The same shutdown, then a restart." },
{ "install", "install [DISK [USER PASS [ESP_MB]]]",
  "Install BoltOS onto another disk: partition it, write both boot chains\n"
  "(legacy MBR and the UEFI ESP), copy the kernel and the filesystem, and\n"
  "create the first account. With no arguments it lists the disks it can\n"
  "install to. With DISK alone it prompts for the account and confirmation.\n"
  "There is a graphical installer on the desktop too." },
{ "dmesg", "dmesg [-N] [save]",
  "The kernel message ring -- the boot log, long after the console scrolled\n"
  "and the desktop took the screen. -N shows the last N lines; `save` writes\n"
  "it to /var/log/kernel.log." },
{ "crashlog", "crashlog [clear]",
  "Crash reports that survived a reboot: registers, the fault decode and a\n"
  "backtrace for every ring-3 fault and kernel panic." },
{ "core", "core [list | show FILE | rm FILE|all]",
  "Core dumps from ring-3 crashes. `show` decodes the fault, prints the\n"
  "registers, and walks the saved stack into a backtrace with every frame\n"
  "named out of the program's own symbol table. The newest eight are kept." },
{ "uptime", "uptime",
  "How long since boot, and the raw tick count." },
{ "run", "run PATH [args...]",
  "Start an ELF64 program in ring 3, pass the arguments through, wait for it\n"
  "and report its exit status. A name with no '/' is looked for in /bin.\n"
  "See SDK.md for how to build one." },
{ "winrun", "winrun [FILE.exe]",
  "Run a Windows x86-64 console executable through the PE32+ loader.\n"
  "With no file, runs the embedded demo. Arguments are not passed through." },
{ "compile", "compile FILE [OUT.exe]",
  "Pack a .c/.cpp/.cs/.py source into a genuine Windows PE32+ executable with\n"
  "the BoltCC or BoltPython runtime baked in. The result runs on Windows and\n"
  "under `winrun` here." },
{ "battery", "battery",
  "Reports that battery telemetry is unavailable; no battery driver is implemented." },
{ "sensors", "sensors",
  "Shows timer ticks and the RTC. Thermal, voltage and fan drivers are unavailable." },
{ "devices", "devices",
  "The platform devices and every PCI function found, with its class." },
{ "version", "version",
  "OS version, architecture, CPU and the current time." },
{ "health", "health",
  "A quick verdict on memory, disk, filesystem and network, with what to do\n"
  "about anything that looks wrong." },
{ "whoami", "whoami",
  "The current username." },
{ "id", "id",
  "uid, gid, home directory and whether the session is currently elevated." },
{ "groups", "groups [USER]",
  "The groups a user belongs to. Membership of `admin` is what `sudo` checks." },
{ "users", "users [list|add|del|passwd|su] ...",
  "The account table. Sub-commands mirror the standalone commands below." },
{ "useradd", "useradd NAME PASSWORD",
  "Create an account and its home directory. Admin only." },
{ "userdel", "userdel NAME",
  "Remove an account. Admin only; the last admin cannot be removed." },
{ "passwd", "passwd [USER]",
  "Change a password. Your own without an argument; anyone else's as admin.\n"
  "Passwords are stored salted and iterated, never in the clear." },
{ "vault", "vault [status] | create [PASS] | unlock [PASS] | lock | destroy [PASS]",
  "An encrypted directory, by default ~/vault. Unlocked it holds ordinary\n"
  "files; locked they are one AES-256-GCM archive beside it and the\n"
  "directory is empty. The key comes from the vault password through\n"
  "PBKDF2-HMAC-SHA256 and is held only while the vault is open, which is\n"
  "why locking the screen, logging out and shutting down can seal it\n"
  "without asking again. A vault left unlocked is plain files, and BoltFS\n"
  "commits those to the disk like any others: lock it before walking away." },
{ "sudo", "sudo COMMAND [args...]",
  "Run one command as root. Members of the `admin` group only, and the\n"
  "elevation lasts exactly that one command." },
{ "logout", "logout",
  "End the session and return to the sign-in screen. Writes the shell\n"
  "history out on the way." },
{ "lock", "lock",
  "Lock the session; the password unlocks it. Ctrl+Alt+L does the same from\n"
  "anywhere in the desktop." },
{ "pkg", "pkg avail|install|remove|list|info|run|update|repo|build|publish ...",
  "The package manager. Packages come from a repository -- a directory or an\n"
  "http:// URL -- are checked against the index's hash, and bring their\n"
  "dependencies with them. `pkg build` and `pkg publish` make new ones here.\n"
  "`pkg` with no argument lists what is installed." },
{ "sh", "sh FILE [args...]",
  "Run a shell script. The language is the one the prompt speaks, because it\n"
  "is the same interpreter: variables (NAME=value, $NAME, ${NAME}), $? for the\n"
  "last status, $1.. and $# for the arguments, if/elif/else/fi, while and for\n"
  "loops with break and continue, functions written NAME() { ... }, and\n"
  "return and exit. A line beginning with # is a comment.\n"
  "\n"
  "    for f in a b c; do\n"
  "        if test -f $f; then echo $f exists; fi\n"
  "    done\n"
  "\n"
  "Keywords like `then` and `do` end a segment, so they need the `;` before\n"
  "them that every shell has always wanted." },
{ "test", "test EXPR   |   [ EXPR ]",
  "Evaluate a condition and succeed or fail, which is what `if` and `while`\n"
  "read. -f FILE, -d DIR and -e PATH ask about the filesystem; -z and -n ask\n"
  "whether a string is empty; = and != compare strings; -eq -ne -lt -le -gt\n"
  "-ge compare numbers. `[` is the same command and wants a closing `]`." },
{ "source", "source FILE [args...]",
  "Run FILE in this shell session, keeping its variables and functions.\n"
  "This is an alias for sh; BoltShell has no subshells." },
{ ".", ". FILE [args...]",
  "Alias for source. See man sh for the supported scripting language." },
{ "[", "[ EXPR ]",
  "The same command as `test`, spelled the way conditions usually look. The\n"
  "closing bracket is a real argument and has to be there." },
{ "set", "set [NAME VALUE]",
  "With no arguments, list the shell variables. With two, set one -- though\n"
  "NAME=VALUE at the prompt does the same thing and needs no command." },
{ "unset", "unset NAME...",
  "Remove shell variables. An unset variable expands to nothing." },
{ "true", "true",
  "Succeed. `while true; do ...; done` is the loop that needs a `break`." },
{ "false", "false",
  "Fail. Useful for the same reason `true` is." },
{ "man", "man COMMAND | man -k WORD | man -c",
  "The page for one command: what it takes, and which of the similar ones it\n"
  "is. -k searches every page for a word, which is how you find a command\n"
  "whose name you do not know. -c lists commands with no page." },
{ "help", "help [COMMAND]",
  "Every command, by category, with a line each. With a name, that command's\n"
  "manual page, just like `man NAME`." },
{ "echo", "echo TEXT...",
  "Print the arguments back, separated by spaces." },
{ "clear", "clear",
  "Clear the screen." },
{ "notify", "notify [-l LEVEL] [-s SOURCE] TEXT | notify list [-a] | read ID | dismiss ID | clear",
  "Post a notification, or read the ones already posted. A notification is a\n"
  "toast bottom-right now and a row in the desktop's notification centre\n"
  "afterwards, so something that finished while you were looking elsewhere is\n"
  "still there when you look back. LEVEL is info, success, warn or error;\n"
  "SOURCE is who is speaking. `list` shows unread, `list -a` everything,\n"
  "`read` marks without deleting, `dismiss` removes one, `clear` removes all." },
{ "screenshot", "screenshot [PATH]",
  "Capture what is on screen to a PNG. With no PATH it writes the next free\n"
  "~/Pictures/screenshot-N.png. Print Screen (F12) does the same thing from the\n"
  "desktop and opens the result in Photos. It reads the panel back rather than\n"
  "the compositor's buffer, so DOOM, the ring-3 browser and the text console\n"
  "capture correctly too." },
{ "rec", "rec start [FPS] [PATH] | rec stop | rec cancel | rec status",
  "Record the screen to an animated PNG. With no PATH it writes the next free\n"
  "~/Videos/screencast-N.png; FPS is the sampling rate (1-30, default 5).\n"
  "Ctrl+Print Screen starts and stops one from the desktop, and a red dot\n"
  "appears in the tray while it runs -- click it to stop.\n"
  "\n"
  "Only the rectangle that changed since the last sample goes into the file, and\n"
  "a frame identical to the one before it is not written at all: the previous\n"
  "frame's duration is extended instead. A terminal session sitting idle costs\n"
  "nothing; a full-screen animation costs a great deal.\n"
  "\n"
  "The encoder runs on the compositor's thread, so the desktop is slower while\n"
  "recording and the frame rate is a request rather than a promise. Each frame's\n"
  "duration is measured rather than assumed, so the result plays back at the\n"
  "speed the machine managed. Recording stops itself at 8 MB or 1800 frames and\n"
  "saves what it has." },
{ "display", "display | display scale NAME | display res NAME | display brightness PCT",
  "The panel, the desktop drawn on it, and the scale between them. With no\n"
  "argument it prints all three plus the modes and scales available, marking\n"
  "the current one with a star.\n"
  "\n"
  "`display scale 200%' divides the logical desktop by two and lets the\n"
  "compositor's frame be blown back up to fill the panel, so every window, every\n"
  "glyph and every app's fixed pixel layout doubles without any app knowing. 100\n"
  "and 200 land on exact pixel blocks and stay sharp; 125 and 150 do not, since\n"
  "the upscale picks nearest. `display scale auto' goes by panel width alone --\n"
  "no monitor reports its physical size, so there is no real DPI to read.\n"
  "\n"
  "A scale that would leave a desktop smaller than 640x480 is declined and said\n"
  "to be declined. `display res 1080p' reprograms the GPU to a real mode.\n"
  "\n"
  "`display brightness 40' dims the screen, and 10 is as dark as it goes -- a\n"
  "black screen nobody can read the way back out of is a brick. Today that is a\n"
  "software dimmer: every pixel is scaled on its way to the panel, because\n"
  "reaching a real backlight means GPU registers or an ACPI method and neither\n"
  "exists on a machine with no panel. Screenshots undo it, so a capture taken at\n"
  "30%% is not a black rectangle. The tray's quick settings has the same slider." },
{ "snap", "snap [ZONE]",
  "Tile the focused window. ZONE is left, right, top-left, top-right,\n"
  "bottom-left, bottom-right, max or restore; with no argument it prints the\n"
  "focused window's zone and outer rectangle. Win+arrow does the same from the\n"
  "keyboard and walks between halves and quarters -- Win+Left then Win+Up gives\n"
  "the top-left quarter -- and dragging a title bar to an edge or a corner snaps\n"
  "on release, with the landing zone previewed while you drag." },
{ "desk", "desk [N] | desk move N | desk list",
  "The virtual desktops. With no argument, lists all four, marks the one you\n"
  "are on and names the windows on each. `desk 2` switches; `desk move 2` sends\n"
  "the focused window there and follows it.\n"
  "From the desktop itself: Win+1..4 switches, Ctrl+Alt+Left/Right walks,\n"
  "Win+Shift+Left/Right takes the focused window along, and the pips at the\n"
  "left of the taskbar do the same with the mouse. A window belongs to the\n"
  "desktop it was opened on; pinned taskbar launchers appear on all of them." },
{ "keys", "keys | keys ACTION CHORD | keys reset [ACTION] | keys save",
  "The global keyboard shortcuts, and how to change them. With no argument,\n"
  "lists every action, its chord and what it does, marking the ones you have\n"
  "changed. A chord is modifiers joined by + and then one key: Ctrl, Alt,\n"
  "Shift, Win, then Left/Right/Up/Down, Home/End, PgUp/PgDn, Del, Tab, Esc,\n"
  "Space, Enter, Back, F1..F12 or a single character.\n"
  "A bare character is refused: binding k on its own would take that letter\n"
  "away from every program. F-keys need no modifier. Two actions cannot share\n"
  "a chord -- unbind one with `keys ACTION none` first. Changes are written to\n"
  "/etc/keys.conf and reloaded at boot." },
{ "kbd", "kbd | kbd NAME | kbd show [NAME] | kbd save",
  "The keyboard layout -- which character each key produces, which is not the\n"
  "same question as which key it is. us, us-intl, uk, de, fr, es, it, se.\n"
  "`kbd show` prints all three levels of every key, because a layout is the\n"
  "one setting you cannot check by trying it: if it is wrong, every attempt to\n"
  "type the thing you want to test comes out wrong too, including the command\n"
  "you would fix it with. Compare the rows against the key caps.\n"
  "AltGr is the RIGHT Alt key and is NOT Alt. On de, fr, es and it it is the\n"
  "only way to type @, the braces and the currency signs; it used to be folded\n"
  "into Alt, which is why those keys did nothing at all.\n"
  "Dead keys: on most European layouts an accent types nothing on its own and\n"
  "the next letter comes out accented. Press it twice, or follow it with a\n"
  "space, to get the accent itself. A pair that does not combine emits both.\n"
  "Latin-1 only. Polish, Czech, Turkish, Greek and Cyrillic need UTF-8 through\n"
  "the console, the editors, the clipboard and the filesystem first, so they\n"
  "are absent rather than present and typing blanks. The layout is kept in\n"
  "/etc/keyboard.conf and reloaded at boot; `keys` is the separate table of\n"
  "global shortcuts." },
{ "mixer", "mixer | mixer CHANNEL PERCENT | mixer CHANNEL mute|unmute|toggle",
  "The volume mixer. Channels are master, media, system, app and capture:\n"
  "master scales the four below it, media is anything playing a file, system\n"
  "is chimes and `play`, app is games and ring-3 programs, and capture is the\n"
  "microphone's input gain (which master does not touch).\n"
  "Mute remembers the level, which is the difference between this and setting\n"
  "a channel to 0 -- unmute puts you back where you were.\n"
  "One honest limit: this machine plays one stream at a time, so a channel's\n"
  "level is applied as the codec's gain while that channel owns the device.\n"
  "The knobs do what you expect; two of them at once is not something the\n"
  "audio path can do. Levels live in /etc/mixer.conf and are loaded at boot.\n"
  "The Mixer window is the same model with faders and meters." },
{ "suspend", "suspend",
  "Suspend to RAM (ACPI S3): the memory is kept refreshed and everything else\n"
  "is powered down. Waking is the firmware's business -- a key, the power\n"
  "button, a lid switch, or `system_wakeup` on a QMP monitor.\n"
  "The filesystem is committed first, and that is not belt-and-braces: a\n"
  "sleeping machine that loses power has lost whatever was only in RAM, which\n"
  "is the whole filesystem tree. It is NOT marked clean, because as far as the\n"
  "next boot is concerned this machine is still running.\n"
  "What does not come back: the application processors. They slept too and\n"
  "need a fresh INIT-SIPI-SIPI, and nothing sends one, so a resumed machine\n"
  "runs on the boot processor alone until it is rebooted. On this scheduler\n"
  "that costs nothing -- the others idle in a hlt loop and no thread is ever\n"
  "placed on one -- but it is true and worth knowing.\n"
  "`power status` says whether S3 is available and, when it is not, which of\n"
  "the two reasons applies: no \\_S3_ in the firmware's DSDT, or no FACS to\n"
  "leave a waking vector in. `power suspend` is the same command." },
{ "lspci", "lspci [-v]",
  "Every PCI function with its name from pci.ids, class and ids.\n"
  "-v adds the full vendor name, the driver that owns it, its IRQ and BARs." },
{ "diskhash", "diskhash NAME [LBA [COUNT]] [-w]",
  "fnv1a64 of COUNT raw sectors from LBA on a disk named by diskinfo.\n"
  "-w writes a pattern to LBA, reads it back, and puts the original back." },
{ "lsusb", "lsusb",
  "Every USB device the xHCI controller enumerated, named from usb.ids,\n"
  "with its class and link speed." },
{ "usb", "usb | usb mount [NAME] | usb umount | usb format NAME --yes [LABEL]",
  "USB storage: what is attached, how big it is, and which volume is mounted.\n"
  "A stick is enumerated at boot, appears in the block layer as usb0, usb1 and\n"
  "so on, and `diskinfo` lists it alongside the ATA, AHCI and NVMe disks.\n"
  "There is no hot-plug: a stick put in after boot is not noticed yet.\n"
  "`usb mount` exists because the FAT32 driver holds one volume at a time, so\n"
  "a machine with a FAT partition inside and a stick in the front can only\n"
  "reach one of them, and which one was decided by driver probe order. This\n"
  "flushes whatever is mounted and switches.\n"
  "A stick that will not mount is never formatted at boot -- that is somebody's\n"
  "disk. `usb format NAME --yes` is how you say you meant it, and the --yes has\n"
  "to be spelled out because there is no undo. It refuses anything that is not\n"
  "removable; a fixed disk is the installer's business.\n"
  "An ext2 stick is mounted read-only at boot by the ext2 driver and read with\n"
  "`ext2`." },
{ "mic", "mic | mic test [SECONDS] | mic rec FILE [SECONDS] | mic gain PERCENT",
  "The input side of the sound card. With no argument, names the jack the\n"
  "codec routed to (Mic, Line in) and whether the ring is open.\n"
  "`mic test` opens the input for a second and reports how many frames the DMA\n"
  "engine produced and what the loudest sample was -- the frame rate is the\n"
  "useful number, because a stream that was never started produces none at all.\n"
  "`mic rec FILE 5` writes five seconds to a WAV at 48 kHz stereo, which is\n"
  "the format captured, with no conversion on the way to the disk.\n"
  "`mic gain` is the same knob as `mixer capture`, and master does not scale\n"
  "it -- turning the speakers down should not turn the microphone down.\n"
  "Under QEMU every recording is silent: no emulated audio backend here can\n"
  "feed sound *into* a guest, so `mic test` reporting 48000 frames at peak 0\n"
  "is the driver working, not failing. The Mixer window's Listen button is\n"
  "the same path with a meter on it." },
{ "logs", "logs [-n LINES] | logs -a | logs save | logs clear",
  "The kernel log that outlives the boot it was written in. `dmesg` shows this\n"
  "boot's ring, which is in RAM; this shows /var/log/kernel.log, which is\n"
  "written there on a clean shutdown and trimmed to stay under a size cap.\n"
  "`logs save` writes the current ring now -- the thing to run before\n"
  "rebooting a machine that has just misbehaved, since a boot that ends badly\n"
  "is exactly the one whose log is otherwise lost. `crashlog` is the separate\n"
  "record of faults and panics." },

{ "ps", "ps",
  "Every thread: its slot, name, state, CPU time and, for ring-3 programs,\n"
  "the pid you would pass to `kill`." },
{ "kill", "kill PID",
  "Terminate a ring-3 process. Its files and the screen are handed back at\n"
  "once; the memory is reclaimed when the scheduler is no longer standing on\n"
  "it. Kernel threads can only be asked, not forced." },
{ "top", "top",
  "A live view of the same list, refreshing until a key is pressed." },
{ "freeze", "freeze PID",
  "Mark a registry task frozen. Advisory only: does not suspend a scheduler thread." },
{ "resume", "resume PID",
  "Mark a registry task running again. Advisory only; see man freeze." },
{ "services", "services",
  "The registered background services and whether each is running." },
{ "service", "service NAME [start|stop|restart|status]",
  "Update or query a service's registry state. Does not start or stop driver threads." },
{ "jobs", "jobs",
  "Reports that commands run synchronously. Background jobs (&) are not supported." },
{ "priority", "priority PID NICE(-20..19)",
  "Change the advisory priority in the task registry. The scheduler remains round-robin." },
{ "monitor", "monitor [SECONDS]",
  "Sample CPU and memory use over time and print what moved." },

{ "netinfo", "netinfo",
  "The interface, its address, netmask, gateway and DNS servers, plus the\n"
  "counters the driver keeps." },
{ "ifconfig", "ifconfig [dhcp | IP MASK GW [DNS]]",
  "Show or set the interface. A static configuration is written to\n"
  "/etc/network.conf and applied again at the next boot; `dhcp` goes back to\n"
  "leasing an address." },
{ "hosts", "hosts [add NAME IP]",
  "The local name table, consulted before DNS. Survives reboots." },
{ "dns", "dns [NAME | -6 NAME | flush]",
  "Resolve a name, show the cache, or empty it. Cached entries expire on the\n"
  "TTL the server gave them. A bare name answers with whichever family this\n"
  "machine can reach; -6 insists on the AAAA record." },
{ "ntp", "ntp [sync | on | off | server IP]",
  "Set the clock from a time server. A wrong clock fails certificate\n"
  "validity checks, which looks like HTTPS being broken rather than like the\n"
  "year being wrong." },
{ "serve", "serve [PORT] [DIR]",
  "An HTTP file server over real accepted connections. Serves DIR (default\n"
  "the working directory) until a key is pressed." },
{ "netget", "netget HOST [PATH] [PORT]",
  "Fetch a URL from a ring-3 program over a real socket -- the demonstration\n"
  "that the socket syscalls work outside the kernel." },
{ "ssh", "ssh [-p PORT] [-w PASSWORD] [USER@]HOST [COMMAND...]",
  "Connect to an SSH-2 server: another BoltOS or any OpenSSH sshd. With a\n"
  "command it runs that one command and exits with its status; without one\n"
  "it is a shell, and the keyboard goes to the far end until it logs out.\n"
  "USER defaults to whoever is signed in here.\n"
  "\n"
  "If ~/.ssh/id_ed25519 exists (see ssh-keygen) it logs in with that key\n"
  "first. Otherwise, or if the key is refused, it asks for a password\n"
  "(password or keyboard-interactive, whichever the server takes). -w gives\n"
  "the password on the command line, for scripts.\n"
  "\n"
  "Host keys can be ssh-ed25519, ecdsa-sha2-nistp256 or RSA (rsa-sha2-256\n"
  "and -512). Ciphers: aes128/256-gcm, aes128/256-ctr with hmac-sha2-256 or\n"
  "its -etm form; key exchange curve25519-sha256 with strict KEX.\n"
  "The server's host key is checked against /etc/ssh/known_hosts: a new host\n"
  "is added and its fingerprint printed, and a host whose key has CHANGED is\n"
  "refused outright. `sshkey known` lists what is remembered and\n"
  "`sshkey forget HOST` drops one ([HOST]:PORT for other ports)." },
{ "ssh-keygen", "ssh-keygen [-f]",
  "Makes your ed25519 key in ~/.ssh/id_ed25519 (OpenSSH's own format, so it\n"
  "can be copied to or from a Mac or Linux box) and prints the public line\n"
  "for the other machine's ~/.ssh/authorized_keys. With a key already there\n"
  "it just prints it; -f replaces it.\n"
  "\n"
  "BoltOS's own sshd also reads ~/.ssh/authorized_keys (ed25519 lines)." },
{ "sshd", "sshd [PORT]",
  "The SSH-2 server: a real encrypted shell on this machine. Needs `sudo` for\n"
  "port 22. `sshkey` shows the fingerprint to check on first connection." },
{ "sshkey", "sshkey",
  "The host key's SHA-256 fingerprint, stable across reboots." },
{ "bind", "bind [-b|-a] [-c] NEW OLD",
  "Plan 9's bind. Afterwards OLD shows what NEW holds, in this namespace only.\n"
  "Plain bind replaces OLD; -b and -a make OLD a union directory with NEW in\n"
  "front of or behind what was there, and ls lists both. -c lets new files\n"
  "be created in NEW. NEW can be a device: '#I' is the network (/net), '#f'\n"
  "the framebuffer, '#s' the /srv board. Quote the #, the shell reads it as\n"
  "a comment.\n"
  "\n"
  "  bind -a '#I' /net       the network as files\n"
  "  bind /n/pi/net /net     use another machine's network instead\n"
  "  bind -bc /tmp/mine /bin put your own programs first\n"
  "\n"
  "Binds belong to the namespace, not the disk: see rfork, ns, unmount." },
{ "mount", "mount [-b|-a] [-c] SOURCE OLD [ANAME]",
  "Attach a 9P2000 file server at OLD. SOURCE is tcp!HOST!PORT (port 564 if\n"
  "left out) or /srv/NAME from `srv`. Works against BoltOS's exportfs, Plan 9,\n"
  "9front, u9fs, diod and the Python and Go 9P servers. Files are fetched\n"
  "when read and written back when written; a file that reports length 0\n"
  "(a device, like a remote /net/tcp/clone) is opened live instead.\n"
  "\n"
  "  mount tcp!10.0.2.2!5640 /n/mac\n"
  "  bind /n/mac/net /net    dial out through the other machine" },
{ "unmount", "unmount [NEW] OLD",
  "Undo a bind or mount at OLD. With NEW only that member of a union goes." },
{ "rfork", "rfork [nNm]",
  "Change this session's namespace. n copies it, so later binds are yours\n"
  "alone; N starts from an empty one (just the disk); m forbids any further\n"
  "mounts or devices, which makes a cheap sandbox: bind what a program may\n"
  "see, rfork m, then run it. Programs get the same thing from the\n"
  "SYS_RFORK syscall. Every ssh login already starts with its own copy." },
{ "ns", "ns",
  "Print the current namespace as the bind and mount lines that build it." },
{ "srv", "srv tcp!HOST!PORT NAME",
  "Dial a 9P server once and post the connection as /srv/NAME, so several\n"
  "mounts (and other sessions) can share it: mount /srv/NAME DIR." },
{ "exportfs", "exportfs [-r] [-p PORT] [DIR]",
  "Serve DIR (default /) over 9P2000 on PORT (default 564, which needs\n"
  "sudo). It serves this namespace's view, so a bound /net goes too. -r\n"
  "refuses writes. No authentication: keep it on networks you trust. Any key\n"
  "stops it.\n"
  "\n"
  "From Linux: mount -t 9p -o trans=tcp,port=5640 HOST /mnt\n"
  "From Plan 9: srv tcp!HOST!5640 bolt; mount /srv/bolt /n/bolt" },
{ "dial", "dial tcp!HOST!PORT [TEXT]",
  "Make a TCP connection using only files: ask /net/cs to translate the\n"
  "address, open /net/tcp/clone, write \"connect\" to it, then talk over\n"
  "/net/tcp/N/data. TEXT is sent first (\\r and \\n work) and the reply is\n"
  "printed. Because it only uses files, it dials through whichever /net is\n"
  "bound, a remote machine's included.\n"
  "\n"
  "  dial tcp!example.com!80 'GET / HTTP/1.0\\r\\nHost: example.com\\r\\n\\r\\n'" },
{ "ping", "ping HOST",
  "ICMP echo, with the round-trip time." },
{ "ping6", "ping6 [ADDRESS]",
  "ICMPv6 echo. With no address it pings the router that advertised itself,\n"
  "since typing out a link-local address by hand is nobody's idea of fun.\n"
  "The interface configures its own IPv6 address at boot: a link-local one\n"
  "from the MAC, and a global one from whatever prefix a router advertises,\n"
  "each checked against the network before it is used. `ifconfig` shows both\n"
  "and the neighbour cache. TCP and UDP are still IPv4-only, so this reaches\n"
  "a neighbour or a router, not a web page." },
{ "trace", "trace HOST",
  "Placeholder: route tracing is not implemented and the command returns failure." },
{ "ports", "ports [-io]",
  "The ports the machine is listening on and the TCP connections it has open,\n"
  "either family. `ports -io` prints the hardware I/O port map instead, which\n"
  "is what this command used to print on the grounds that there was no network\n"
  "stack to report -- which stopped being true a long time ago." },
{ "download", "download URL [DEST]",
  "Fetch a URL over HTTP or HTTPS into a file. This is one of the ways a\n"
  "program built elsewhere gets onto the machine (see SDK.md)." },
{ "browse", "browse URL|FILE",
  "Fetch a page and render its text to the terminal -- no layout, just the\n"
  "content. The Browser app is the one with a layout engine." },
{ "domq", "domq URL|FILE SELECTOR",
  "Parse a page and print the elements matching a CSS selector." },
{ "domlayout", "domlayout URL|FILE",
  "Parse and lay out a page, printing the box tree with each box's geometry." },
{ "upload", "upload FILE",
  "Placeholder: upload is unavailable. Use share for LAN transfers or serve for HTTP." },
{ "wifi", "wifi [status|scan|connect SSID [PASS]|disconnect|list|forget SSID|radio on|off]",
  "Join and manage 802.11 networks. `wifi scan` lists what is in range with\n"
  "its signal and security; `wifi connect SSID PASS` authenticates,\n"
  "associates, runs the WPA2 four-way handshake and asks for an address by\n"
  "DHCP. A network that joins is remembered in /etc/wifi.conf (mode 0600)\n"
  "and rejoined at the next boot without being asked; `wifi forget` stops\n"
  "that. The Network app on the desktop is the same thing with a list and a\n"
  "passphrase box.\n"
  "\n"
  "About the radio: no 802.11 device exists in QEMU and there is no card in\n"
  "the development machine, so `wifi radio on` starts a built-in one --\n"
  "an access point inside the kernel, bridged to the wired interface, with\n"
  "no PHY. Everything above it is the real stack: real frames, real\n"
  "WPA2-PSK, real CCMP. A driver for an actual chipset binds to the same\n"
  "seam (struct wifi_radio) and nothing above it changes.\n"
  "\n"
  "WEP is refused rather than joined, and a WPA3-only network is listed and\n"
  "refused -- SAE is not implemented." },
{ "firewall", "firewall [on|off|status|stats|clear|add|del|default] ...",
  "Packet filtering rules, with per-rule pass and block counters. The\n"
  "Security app on the desktop is the same rules with buttons." },
{ "share", "share [recv [NAME] | send IP PATH | PATH]",
  "Transfer files between BoltOS machines over UDP port 7373. Start share recv\n"
  "on the receiver, then share send IP PATH on the sender. share PATH discovers peers." },
{ "scan", "scan",
  "Enumerate PCI devices. Network discovery is not implemented by this command." },
{ "webx", "webx [URL|PATH]",
  "The web browser as a ring-3 program: it takes the framebuffer, parses,\n"
  "lays out and runs JavaScript entirely outside the kernel, and gives the\n"
  "screen back when you press q." },

{ "fat", "fat ls|cat|write|mkdir ...",
  "Read and write a FAT32 volume -- the filesystem every other operating\n"
  "system can also read." },
{ "ext2", "ext2 ls|cat PATH",
  "Read an EXT2 volume." },
{ "power", "power status | power off | power reboot",
  "`power off` and `power reboot` are the same as `poweroff` and `reboot`.\n"
  "\n"
  "`power status` says where the machine's power is coming from, and is honest\n"
  "about how little that is. A battery on a PC is an ACPI control-method device\n"
  "-- its charge is read by executing the firmware's AML bytecode, and BoltOS\n"
  "has no AML interpreter. What can be read without one is the FADT's power\n"
  "management profile, which distinguishes \"there is no battery here\" from\n"
  "\"there is one and I cannot read it\". It also prints the brightness level\n"
  "and what is applying it -- see `display brightness`." },
{ "cpus", "cpus",
  "Every logical CPU the firmware reported and which ones came up under SMP." },
{ "acpiinfo", "acpiinfo",
  "The ACPI tables that were found, and what the APIC and HPET are set to." },
{ "play", "play FILE | play [HZ] [MS]",
  "Play sound through whichever codec the machine has: Intel HDA, an AC'97, or\n"
  "the PC speaker if it has neither.\n"
  "With a path, plays a WAV file -- PCM, 8- or 16-bit, any sample rate and\n"
  "channel count. It is resampled to the 48 kHz stereo the codecs want as it\n"
  "streams, so nothing has to be converted in full before it starts. The system\n"
  "sounds live in /usr/share/sounds.\n"
  "With a number, plays a tone (defaults: 440 Hz, 400 ms). A first argument\n"
  "that does not begin with a digit is taken as a path.\n"
  "Either way it reports how long the audio really lasted -- on a PCM codec\n"
  "that is how long the samples took to play, so a figure well short of the\n"
  "one expected means the audio never reached the speakers." },
{ "media", "media [status|list|open FILE|play|pause|stop|next|prev|track N|seek POS|vol N|repeat on|off]",
  "The Media player's transport, from a prompt. There is one player: this and\n"
  "the window are two sets of controls on the same track.\n"
  "`media open FILE` loads a WAV file, makes the other .wav files in its folder\n"
  "the playlist, shows the window and starts playing. Unlike `play`, it returns\n"
  "immediately -- the desktop's main loop feeds the codec half a second at a\n"
  "time, so the track keeps playing while you do something else, and keeps\n"
  "playing when its window is minimised or on another desktop.\n"
  "The window it opens does not take the keyboard: the caret stays in the\n"
  "shell you typed into, so the next thing you type is a command and not a\n"
  "space bar. Raise the window from the taskbar to use the buttons.\n"
  "`seek` takes M:SS, a number of seconds, or +/-N to move relative to where\n"
  "the track is now. `vol` is the system volume, the same one the tray slider\n"
  "and Ctrl+wheel over the taskbar change.\n"
  "`status` reports the position that is audible now, which is behind the\n"
  "decoder by up to the half second it has already handed to the device.\n"
  "Playback needs the desktop running: in safe mode nothing would feed the\n"
  "codec, and the command says so rather than appearing to work." },
{ "dhcp", "dhcp",
  "Request a lease now, rather than waiting for the boot-time attempt." },
{ "clip", "clip show | set TEXT... | clear | history [clear] | restore N | pin N | forget N",
  "The system clipboard, shared with every GUI app. It carries one item of one\n"
  "kind: text, an image, or a list of files. `show` says which -- an image\n"
  "reports its size, files list their paths.\n"
  "Copy a picture with Ctrl+C in Photos or Paint; paste it into Paint, or into\n"
  "a folder in File Explorer, where it is written out as a PNG. Copying a file\n"
  "in File Explorer also puts its path here as text, so it can be pasted into\n"
  "Notes or a Terminal.\n"
  "Every write is also kept: `history` lists the last sixteen newest-first,\n"
  "`restore N` puts one back on the clipboard, and `pin N` exempts it from\n"
  "both eviction and `history clear`. The Clipboard app is the same ring with\n"
  "a window on it; Win+V opens it." },
{ "crash", "crash ring3 [null|div|ud|stack] | crash null|div|ud",
  "Fault on purpose. `crash ring3` runs /bin/crashme, which dies while the\n"
  "machine carries on -- that is the per-process isolation demonstration, and\n"
  "it leaves a core dump for `core show`. Without `ring3` it panics the\n"
  "kernel, which is exactly as drastic as it sounds." },

{ "python", "python [FILE.py]",
  "The BoltPython interpreter: a REPL, or run a file." },
{ "cc", "cc [-E] [-g] [-S] [-N] [-o OUT] [-I DIR] [-D NAME[=VAL]] FILE...",
  "Compile and run C, C++ or C#. Several files are preprocessed and combined\n"
  "into one translation unit -- a unity build, since BoltCC has no linker --\n"
  "so a program really can be split across files with headers between them.\n"
  "-E prints the preprocessed text, -g runs it under the debugger, and the\n"
  "dialect comes from the first file's extension.\n"
  "\n"
  "Without -N a program runs on BoltCC's bytecode VM, which is the whole\n"
  "language. -N compiles it through `as` into a native ELF64 the machine runs\n"
  "directly, and -S prints that x86-64 instead of assembling it. Native is a\n"
  "subset -- integers, functions, control flow, printf and puts -- because a\n"
  "native value has nowhere to carry the VM's type tag. Arrays, structs, the\n"
  "builtin library and strings used as values are named as the reason rather\n"
  "than compiled into something that would run and be wrong.\n"
  "\n"
  "Structs work: fields, . and ->, arrays of them, and a field that refers to\n"
  "the struct's own type. A struct is a reference, so passing one to a\n"
  "function does not copy it -- changing a field inside changes the caller's\n"
  "struct. That is what passing a pointer does in C and not what passing a\n"
  "struct does, and there are no types here to tell the two apart." },
{ "as", "as [-c] FILE.asm [-o OUT]",
  "Assemble x86-64. Without -c the output is an ELF64 program `run` can\n"
  "execute and `pkg` can ship; with -c it is a relocatable object for `ld`,\n"
  "which is how a program stops having to fit in one file. NASM syntax, and a\n"
  "working subset of the instruction set rather than all of it -- an\n"
  "instruction it does not know is named rather than assembled into something\n"
  "else.\n"
  "\n"
  "Sections .text and .data, `global` to publish a name (and, in a program, to\n"
  "choose the entry point -- _start by default), `extern` to use one this file\n"
  "does not define, labels, db/dw/dd/dq, resb and equ. [reg], [reg+disp] and\n"
  "[label] address memory; a [label] is assembled RIP-relative. Registers may\n"
  "be named 64-bit, 32-bit or by their low byte (rax, eax, al); a byte or\n"
  "qword in front of a bracket says how wide a memory operand is where nothing\n"
  "else does.\n"
  "\n"
  "Without -c every name has to be resolvable here. With it, one that is not\n"
  "becomes a relocation and the linker's problem, and the object it writes is\n"
  "ordinary enough that nm, readelf and ld.lld read it.\n"
  "\n"
  "See also: ld, ar, make." },
{ "ld", "ld [-o OUT] [-e ENTRY] FILE.o|LIB.a ...",
  "Link objects and archives into a program. -o names the output (a.out by\n"
  "default), -e the entry point (_start), -v prints what the link did.\n"
  "\n"
  "Objects join in the order given. An archive is different: a member joins\n"
  "only if it defines a name still missing, and the archives are scanned again\n"
  "until a pass adds nothing -- so an archive that needs another one links\n"
  "whichever way round you list them, which is not true of ld(1).\n"
  "\n"
  "Undefined and duplicate names are errors that say which file, rather than\n"
  "a program that jumps to zero. The symbol table goes into the output, so a\n"
  "crash in the result comes back with names in it (see: core).\n"
  "\n"
  "See also: as, ar, make, run." },
{ "ar", "ar r|t|x ARCHIVE.a [FILE ...]",
  "Static libraries. `ar r lib.a a.o b.o` adds or replaces members, `ar t`\n"
  "lists them, `ar x` extracts. The key letter comes first and without a dash,\n"
  "the way every Makefile writes it; modifiers after it (c, s, u, v) are\n"
  "accepted and ignored.\n"
  "\n"
  "The format is System V ar, so an archive built here can be unpacked on any\n"
  "Unix and one built there links here. No symbol index is written: `ld` reads\n"
  "each member's own symbol table to decide what it wants.\n"
  "\n"
  "See also: ld, as." },
{ "make", "make [-f FILE] [-C DIR] [-n] [-s] [TARGET ...]",
  "Build by rules. A makefile is `target: prerequisites` followed by\n"
  "tab-indented recipe lines, which are ordinary shell lines -- pipes,\n"
  "redirection and shell variables all work in them.\n"
  "\n"
  "Understood: variables (= := +=), $(NAME) and ${NAME}, the automatic $@\n"
  "(target), $< (first prerequisite) and $^ (all of them), pattern rules with\n"
  "one %, .PHONY, # comments, and several targets sharing one recipe. The\n"
  "default goal is the first target whose name does not start with a dot.\n"
  "Not understood: conditionals, include, $(wildcard) and friends, suffix\n"
  "rules, and parallel jobs.\n"
  "\n"
  "A recipe may be indented with spaces instead of a tab. make(1) refuses\n"
  "that; here it is necessary, since `write` takes no escapes and the shell\n"
  "reads a typed Tab as a request to complete a filename -- so a makefile\n"
  "written on this machine cannot contain a tab.\n"
  "\n"
  "A target is rebuilt when a prerequisite DIFFERS from what it was when that\n"
  "target was last built -- not when it is newer. File times on this machine\n"
  "are uptime ticks and are persisted, so after a reboot a freshly edited\n"
  "source carries a smaller number than the object built from it last week,\n"
  "and every other make would decide it was up to date and quietly skip it.\n"
  "The record lives in .make.stamp beside the makefile; delete it and the\n"
  "next build does everything once.\n"
  "\n"
  "-n prints the recipes without running them, -s runs them without printing.\n"
  "\n"
  "See also: as, ld, ar, cc, build." },
{ "build", "build [-t TARGET] [-l] [-g] [-o FILE] [DIR]",
  "Build a project rather than a file list: DIR's build.txt names its\n"
  "targets, each with its sources, include directories and macros. -l lists\n"
  "them without building. A directory with no build.txt builds every source\n"
  "in it. The Code app's Run button resolves the same target." },
{ "vcs", "vcs init|add|status|commit|log|show|diff|checkout|branch ...",
  "Local version control. `vcs init` starts a repository in the working\n"
  "directory; `add` stages, `commit -m` records, `log` walks the history,\n"
  "`diff` shows what changed since the last commit, and `checkout N` puts an\n"
  "earlier commit back on disk." },
{ "js", "js [-c CODE | FILE.js]",
  "The JavaScript engine, running in ring 3." },
{ "libctest", "libctest",
  "Self-test the freestanding C library: string, memory, printf, math, files." },
{ "nstest", "nstest",
  "Self-test the ported NetSurf libraries (nsurl, libwapcaplet, libhubbub,\n"
  "libcss, libdom)." },

{ "focus", "focus [on|off]",
  "Toggle the focus flag and record the event. No notification service is connected yet." },
{ "snapshot", "snapshot [save NAME | restore NAME | list]",
  "Copy the current directory tree into /.snap/NAME. Restore merges it into\n"
  "the current directory; extra files are not removed. vcs keeps commit history." },
{ "timeline", "timeline",
  "What has happened on this machine, in order." },
{ "doctor", "doctor",
  "Look for the things that commonly go wrong and offer to fix them." },
{ "assistant", "assistant [QUESTION]",
  "The built-in terminal assistant: what a command is for, and which one to\n"
  "use for a given job." },
{ "sandbox", "sandbox COMMAND [args...]",
  "Run a command with /tmp/.sandbox as its working directory, then restore cwd.\n"
  "Absolute paths still work; this does not isolate filesystem writes or privileges." },
{ "workspace", "workspace [list | save NAME | restore NAME]",
  "Save a working-directory bookmark in memory, or change to a saved directory.\n"
  "Bookmarks last for this boot; window layouts are not saved." },
{ "panic", "panic",
  "Ask for confirmation, then trigger a kernel panic. Recovery requires a reboot." },
{ "story", "story",
  "The machine's log, written as prose rather than as records." },
};

#define NMAN ((int)(sizeof(MAN) / sizeof(MAN[0])))

static const manpage_t *find(const char *name) {
    for (int i = 0; i < NMAN; i++)
        if (!strcmp(MAN[i].name, name)) return &MAN[i];
    return 0;
}

static int contains(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    for (const char *p = hay; *p; p++) {
        const char *a = p, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

static void show(const manpage_t *m) {
    const command_t *c = cmd_lookup(m->name);
    kprintf("%s - %s\n\n", m->name, c ? c->help : "");
    kprintf("usage: %s\n\n", m->usage);
    kprintf("%s\n", m->body);
}

int cmd_man(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: man COMMAND     the page for one command\n"
                "       man -k WORD     every page mentioning WORD\n"
                "       man -c          commands with no page (should be none)\n"
                "\n%d pages. `help` lists every command with a line each.\n", NMAN);
        return 0;
    }

    if (!strcmp(argv[1], "-c")) {
        int missing = 0;
        for (int i = 0; i < commands_count; i++)
            if (!find(commands[i].name)) { kprintf("  no page: %s\n", commands[i].name); missing++; }
        kprintf("%d command%s, %d page%s, %d missing\n",
                commands_count, commands_count == 1 ? "" : "s",
                NMAN, NMAN == 1 ? "" : "s", missing);
        return missing ? 1 : 0;
    }

    if (!strcmp(argv[1], "-k")) {
        if (argc < 3) { kprintf("usage: man -k WORD\n"); return 1; }
        int hits = 0;
        for (int i = 0; i < NMAN; i++) {
            if (!contains(MAN[i].name, argv[2]) && !contains(MAN[i].usage, argv[2]) &&
                !contains(MAN[i].body, argv[2])) continue;
            const command_t *c = cmd_lookup(MAN[i].name);
            kprintf("  %-10s %s\n", MAN[i].name, c ? c->help : MAN[i].usage);
            hits++;
        }
        if (!hits) kprintf("  (nothing mentions '%s')\n", argv[2]);
        return 0;
    }

    const manpage_t *m = find(argv[1]);
    if (!m) {
        if (cmd_lookup(argv[1]))
            kprintf("man: no page for '%s' yet -- `help %s` has its summary\n",
                    argv[1], argv[1]);
        else
            kprintf("man: no such command: %s\n", argv[1]);
        return 1;
    }
    show(m);
    return 0;
}
