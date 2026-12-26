import { links } from './site'

export const thunder = {
  dates: 'December 2026',
  guide: links.blob('thunder/README.md'),
  tree: links.tree('thunder'),
}

export const thunderNumbers = [
  { value: '1.1', unit: 'MB', label: 'the whole kernel: drivers, network, disks and sound' },
  { value: '11', unit: '', label: 'languages the desktop speaks, picked at the first start' },
  { value: '113', unit: '', label: 'programs in Apps, picked because people use them' },
  { value: '0', unit: '', label: 'lines of the Linux kernel, and no virtual machine underneath' },
]

export type ThunderFeature = { title: string; body: string; shot?: string }

export const thunderFeatures: ThunderFeature[] = [
  {
    title: 'A clean desktop',
    body: 'A panel, a menu that finds programs, files and settings, and windows that stay out of your way. Firefox, Files, a text editor, pictures, video, PDF, a calculator, a clock and a calendar are there. Everything else waits until you ask for it.',
    shot: 'thunder_desktop',
  },
  {
    title: 'The programs you already use',
    body: 'Firefox, Minecraft, VS Code, Discord, Spotify and LibreOffice run as their makers ship them, because our own kernel answers the system calls they were built for. Open an .exe and ThunderOS offers to get Wine. Anything 64-bit from Debian 13 installs with apt.',
    shot: 'thunder_apps',
  },
  {
    title: 'Settings that make sense',
    body: 'Two monitors, the size of everything, Wi-Fi, sound, printers, power, storage and people, all in one window with a search box. If a new resolution looks wrong, it goes back by itself.',
    shot: 'thunder_settings',
  },
  {
    title: 'Hard to lose anything',
    body: 'The disk keeps a journal, so losing power doesn’t break it. When memory runs out, unused things get squeezed before anything has to close. A signed update keeps the version before, and brings it back if the new one doesn’t reach the desktop.',
  },
  {
    title: 'Install it, or carry it',
    body: 'Try it from a stick without touching your disk, install it on its own or next to Windows, or write the USB edition and take your files, settings and programs from PC to PC.',
  },
]

export const thunderDownloads = [
  {
    id: 'thunder-iso',
    name: 'Try and install',
    file: 'thunderos.iso',
    size: '642 MB',
    href: '/pkg/thunder/thunderos.iso',
    blurb: 'Starts from a stick or a disc and changes nothing on your PC, until you pick Install ThunderOS.',
    bestFor: 'A first look, or a PC you want to keep it on',
  },
  {
    id: 'thunder-usb',
    name: 'USB edition',
    file: 'thunderos-usb.iso',
    size: '642 MB',
    href: '/pkg/thunder/thunderos-usb.iso',
    blurb: 'Lives on the stick. Everything you make and install stays there and moves along to the next PC.',
    bestFor: 'A fast USB 3 stick, 16 GB or more',
  },
]

export const thunderSteps = [
  { t: 'Write the stick', body: 'Use balenaEtcher, or Rufus in DD mode. Everything on the stick gets erased, and copying the file over won’t boot.' },
  { t: 'Start from it', body: 'Turn Secure Boot off, then pick the stick in the PC’s boot menu. That’s often F8, F11 or F12. Older PCs with a BIOS work too.' },
  { t: 'Look around', body: 'Language, keyboard, Wi-Fi and a look, and you’re on the desktop. You can skip all of it.' },
  { t: 'Keep it', body: 'Pick Install ThunderOS. To keep Windows, make 12 GB or more free there first, and the PC asks at every start which one you want. Back up before you install anything.' },
]

export const thunderLimits = [
  'It’s new, and it has met very few real PCs. Try it from a stick before you install it.',
  'There’s no 3D on the graphics card yet. The processor draws it, so big games are out of reach.',
  'NVIDIA and AMD cards use the picture their firmware sets up. A new resolution takes a restart, and a second monitor only works if the firmware lights it.',
  'Wi-Fi works on most Intel cards, some Atheros ones, and Realtek’s RTL8821CE and RTL8811CU sticks. Most wired cards, USB network adapters and Android phones with USB tethering work too. Many of these drivers have only met an emulator.',
  'No Bluetooth, sleep, USB headsets or HDMI sound yet. Laptops start, but without battery or brightness.',
  'exFAT sticks are read-only and NTFS doesn’t open. FAT32 sticks can be read and written.',
]
