#!/usr/bin/env python3
# Which chips each driver takes, picked out of pci.ids and usb.ids by name. ids.py OUT.h
import re, sys
def read(path):
    d, v = {}, None
    for l in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'([0-9a-f]{4})  (.*)', l)
        if m: v = int(m[1], 16); d[v] = {}; continue
        m = re.match(r'\t([0-9a-f]{4})  (.*)', l)
        if m and v is not None: d[v][int(m[1], 16)] = m[2].strip()
        elif not l.startswith(('\t', '#', '\n')): v = None
    return d
pci, usb = read('pci.ids'), read('usb.ids')
NOT = r'Virtual Function|Unprogrammed|KCS|UART|IPMI interface|EHCI|SATA|Fiber|Serdes|SerDes|SFP|Backplane|backplane|802\.11|Wireless|Card Reader|Modem|10-?Gigabit|10 ?GbE|Crypto|Dummy'
def short(maker, s):       # "Ethernet Connection (12) I219-V" is an "Intel I219-V" to everybody else
    m = re.search(r'\b(I2\d\d-?\w*|I35\d|8\d{4}[A-Z0-9]*(?:-\d)?|BCM\d{4,5}\w*|88E[C\d]\d+\w?|AR8\d{3}|QCA8\d{3}|Killer E\d+\w*|JMC2\d0|AQC\d+\w*|RTL-?81\w+(?:/\w+)*|RTL810xE|RTL8\w+|MCP\w+|CK8\w*|nForce\d?|3[cC]\w+(?:-\w+)*|VT\d{4}|DP83\d+|SiS\d+|DM9\d+)', s)
    return (maker + ' ' + (m[1] if m else re.sub(r' ?(PCI|PCI-E|PCIe|PCI Express)? ?(Gigabit|Fast)? ?(Ethernet|Network).*', '', s))).replace('Realtek Killer', 'Killer').replace('Atheros Killer', 'Killer').replace('Atheros QCA', 'Qualcomm QCA').strip()
def pick(vendor, pat, maker, no=NOT): return [(vendor, d, short(maker, s)) for d, s in sorted(pci.get(vendor, {}).items()) if re.search(pat, s) and not re.search(no, s)]
F = {
    'E1000': pick(0x8086, r'^8254[0145-7]\w*\b', 'Intel'),
    'E1000E': pick(0x8086, r'^(8257[1-4]\w*|82583V|80003ES2LAN)\b', 'Intel'),
    'ICH': pick(0x8086, r'^(82566\w*|82567\w*|82562(V|G|GT)(-\d)?) .*Network Connection', 'Intel'),
    'PCH': pick(0x8086, r'^8257[789]\w*|^Ethernet Connection .*I21[789]', 'Intel'),
    'IGB': pick(0x8086, r'^(82575|82576|82580|I350|I354|I210|I211)\w*\b|^DH89\w+ Series Gigabit', 'Intel'),
    'IGC': pick(0x8086, r'I22[0-9]', 'Intel'),
    'RTL': pick(0x10EC, r'RTL-?8(111|168|169|101E|102|103|105|106|110|136|411)|RTL810x|RTL8104|Killer E2[56]00', 'Realtek') + [(0x1186, 0x4300, 'D-Link DGE-528T'), (0x1186, 0x4302, 'D-Link DGE-530T'), (0x1259, 0xC107, 'Realtek RTL8169'), (0x16EC, 0x0116, 'USRobotics 997902'), (0x1737, 0x1032, 'Linksys EG1032')],
    'RTFAST': pick(0x10EC, r'^RTL812[5-9]|Killer E[35]000', 'Realtek', 'Wireless|802|10GbE'),
    'L1C': pick(0x1969, r'^AR8(131|132|151|152)', 'Atheros'),
    'ALX': pick(0x1969, r'^(AR816|QCA817|Killer)', 'Atheros'),
    'TG3': pick(0x14E4, r'Net(Xtreme|Link) (BCM)?57\d\d|NetXtreme BCM5901|Net(Xtreme|Link) BCM5\d{4}\b|NetLink BCM5906', 'Broadcom', NOT + r'|NetXtreme II|NetXtreme-|BCM570[0-4]|5700S'),
    'YUKON': pick(0x11AB, r'^88E80(3|4|5|7)\d|^Yukon Optima', 'Marvell') + [(0x1148, 0x9000, 'SysKonnect SK-9S'), (0x1148, 0x9E00, 'SysKonnect SK-9E'), (0x1148, 0x9E01, 'SysKonnect SK-9E'), (0x1186, 0x4B00, 'D-Link DGE-560T'), (0x1186, 0x4001, 'D-Link DGE-550SX'), (0x1186, 0x4B02, 'D-Link DGE-560SX'), (0x1186, 0x4B03, 'D-Link DGE-550T')],
    '3COM': [(0x10B7, d, '3Com EtherLink XL') for d in (0x9000, 0x9001, 0x9004, 0x9005, 0x9006, 0x9050, 0x9051, 0x9054, 0x9055, 0x9056, 0x9058, 0x9200, 0x9201, 0x9202, 0x9210, 0x9800, 0x9805, 0x7646)],
    'TULIP': [(v, d, '') for v, l in ((0x1011, (0x0009, 0x0019)), (0x1317, (0x0981, 0x0985, 0x1985, 0x9511)), (0x1113, (0x1216, 0x1217, 0x9511)), (0x13D1, (0xAB02, 0xAB03, 0xAB08)), (0x10B7, (0x9300,)), (0x1282, (0x9009, 0x9100, 0x9102, 0x9132)), (0x11AD, (0x0002, 0xC115)), (0x10D9, (0x0512, 0x0531)), (0x125B, (0x1400,)), (0x14F1, (0x1803,)), (0x115D, (0x0003, 0x0005, 0x0007, 0x000B, 0x000F, 0x0103))) for d in l],
    'E100': pick(0x8086, r'^8255[179]|PRO/100 V|^82562(EZ|ET)|^8255xER|^82801[\w/]+ .*Ethernet Controller', 'Intel', NOT + '|Gigabit') + [(0x8086, 0x27DC, 'Intel PRO/100 VE')],
}
for name, l in {
    'R8139': [(0x018A, 0x0106), (0x021B, 0x8139), (0x10EC, 0x0139), (0x10EC, 0x8138), (0x10EC, 0x8139), (0x1113, 0x1211), (0x1186, 0x1300), (0x1186, 0x1340), (0x1259, 0xA117), (0x1259, 0xA11E), (0x13D1, 0xAB06), (0x14EA, 0xAB06), (0x1743, 0x8139), (0x4033, 0x1360)],
    'PCNET': [(0x1022, 0x2000)],
    'NE2K': [(0x1050, 0x0940), (0x1050, 0x5A5A), (0x10BD, 0x0E34), (0x10EC, 0x8029), (0x1106, 0x0926), (0x11F6, 0x1401), (0x12C3, 0x0058), (0x12C3, 0x5598), (0x4A14, 0x5000), (0x8E2E, 0x3000)],
}.items(): F[name] = [(v, d, '') for v, d in l]
def upick(pat, more=(), no=r'802\.11|Wireless|Bluetooth|Hub|hub'): return [(v, p, re.sub(r' ?(10/100|10/100/1000|Gigabit|Fast)? ?(Ethernet|Network).*', '', s).strip()) for v in sorted(usb) for p, s in sorted(usb[v].items()) if re.search(pat, s) and not re.search(no, s)] + list(more)
F['AX772'] = [(v, p, 'ASIX AX88772') for v, p, _ in upick(r'AX88772', [(0x05AC, 0x1402, ''), (0x17EF, 0x7203, ''), (0x13B1, 0x0018, ''), (0x04F1, 0x3008, ''), (0x1557, 0x7720, ''), (0x0DF6, 0x0056, '')])]
F['AX179'] = [(v, p, 'ASIX AX88179') for v, p, _ in upick(r'AX88179', [(0x0B95, 0x178A, ''), (0x2001, 0x4A00, ''), (0x04E8, 0xA100, ''), (0x050D, 0x0128, '')])]
F['LAN95'] = [(v, p, 'Microchip LAN95xx') for v, p, _ in upick(r'LAN95\d\d|SMSC95\d\d', [(0x0424, 0x9730, ''), (0x0424, 0x9900, ''), (0x0424, 0x9906, '')])]
F['DM96'] = [(v, p, 'Davicom DM9601') for v, p, _ in upick(r'DM9601|DM9000E|ZT6688', [(0x0A46, 0x8515, ''), (0x0A47, 0x9601, ''), (0x0A46, 0x0268, '')])]
F['USBNAME'] = [(v, p, s) for v, p, s in upick(r'RTL ?815\d', no='hub|8150|8151')]
F['USBNAME'] = [(v, p, 'Realtek ' + re.search(r'RTL ?(815\w+)', usb[v][p])[0].replace(' ', '')) for v, p, s in F['USBNAME']] + F['AX772'] + F['AX179'] + F['LAN95'] + F['DM96'] + [(0x0525, 0xA4A2, 'USB network cable')]
out = ['// Made by ids.py from pci.ids and usb.ids', '#pragma once']
for f, l in F.items(): out.append('#define NIC_%s(X) %s' % (f, ' '.join('X(0x%04X, 0x%04X, "%s")' % i for i in l)))
open(sys.argv[1], 'w').write('\n'.join(out) + '\n')
print('network cards: ' + ', '.join('%s %d' % (f.lower(), len(l)) for f, l in F.items()))
