#!/usr/bin/env python3
# Two GTK themes from one set of rules: Adwaita's widgets, with the bumps sanded off. Also draws the wallpapers.
# Dialogs keep their title to themselves, the bar above them says it already.
import os, random, re, sys
R = sys.argv[1]
P = {'Thunder': dict(dark='-dark', bg='#16181d', sf='#1d2026', up='#282c35', hov='#313641', ln='#343944', fg='#e4e7ec', dim='#8d95a3', ac='#f2b63c', on='#1a1405', sel='#4a3d1f', selfg='#ffffff', tint='#f3dcab'),
     'Thunder-Light': dict(dark='', bg='#f5f5f3', sf='#ffffff', up='#e8e8e4', hov='#deded9', ln='#d0d0ca', fg='#1e2127', dim='#656c79', ac='#b87900', on='#ffffff', sel='#f6e3b8', selfg='#1e2127', tint='#f6e3b8')}
C = '''@import url("resource:///org/gtk/libgtk/theme/Adwaita/gtk-contained%(dark)s.css");
@define-color theme_bg_color %(bg)s; @define-color theme_fg_color %(fg)s; @define-color theme_base_color %(sf)s; @define-color theme_text_color %(fg)s; @define-color theme_selected_bg_color %(sel)s; @define-color theme_selected_fg_color %(selfg)s; @define-color theme_unfocused_bg_color %(bg)s; @define-color theme_unfocused_fg_color %(fg)s; @define-color theme_unfocused_base_color %(sf)s; @define-color theme_unfocused_text_color %(fg)s; @define-color theme_unfocused_selected_bg_color %(up)s; @define-color theme_unfocused_selected_fg_color %(fg)s; @define-color borders %(ln)s; @define-color insensitive_fg_color %(dim)s;
* { text-shadow: none; -gtk-icon-shadow: none; box-shadow: none; outline-color: %(ac)s; }
window, .background, dialog, messagedialog { background-color: %(bg)s; color: %(fg)s; }
decoration, decoration:backdrop { border-radius: 5px 5px 0 0; box-shadow: none; margin: 0; border: 1px solid %(ln)s; }
.csd.popup decoration, menu, .menu, .context-menu, popover, popover.background { background-color: %(sf)s; border: 1px solid %(ln)s; border-radius: 5px; color: %(fg)s; }
menuitem { padding: 5px 9px; border-radius: 3px; } menuitem:hover, menu menuitem:hover, .menu menuitem:hover, .context-menu menuitem:hover { background-color: %(up)s; color: %(fg)s; } menubar, .menubar { background-color: %(bg)s; color: %(fg)s; } menubar > menuitem { padding: 5px 9px; } menubar > menuitem:hover { background-color: %(up)s; color: %(fg)s; box-shadow: none; }
headerbar, .titlebar, headerbar:backdrop { background-image: none; background-color: %(sf)s; border: none; border-bottom: 1px solid %(ln)s; min-height: 34px; padding: 2px 8px; color: %(fg)s; }
dialog headerbar .title, dialog headerbar .subtitle, printdialog headerbar .title { opacity: 0; } dialog headerbar, printdialog headerbar, dialog decoration, printdialog decoration { border-radius: 0; }
messagedialog.background .titlebar, messagedialog.background .titlebar:backdrop { background-image: none; background-color: %(bg)s; border: none; box-shadow: none; min-height: 0; padding: 0; }
toolbar, .toolbar, .primary-toolbar, actionbar > revealer > box, statusbar, .path-bar { background-image: none; background-color: %(bg)s; border-color: %(ln)s; color: %(fg)s; }
button, headerbar button, toolbar button, spinbutton button { background-image: none; background-color: %(up)s; border: 1px solid %(ln)s; border-radius: 4px; color: %(fg)s; }
button:hover, headerbar button:hover { background-image: none; background-color: %(hov)s; border-color: %(ln)s; } button:active, button:checked, headerbar button:checked { background-image: none; background-color: %(hov)s; border-color: %(dim)s; color: %(fg)s; }
button:disabled { background-color: %(bg)s; color: %(dim)s; border-color: %(ln)s; } button.flat, toolbar button, .titlebutton, headerbar button.titlebutton, notebook button.flat, .path-bar button { background-color: transparent; border-color: transparent; } button.flat:hover, toolbar button:hover, .path-bar button:hover { background-color: %(up)s; } .path-bar button:checked { background-color: %(up)s; border-color: %(ln)s; }
button.suggested-action, button.suggested-action:hover, button.suggested-action:active, headerbar button.suggested-action { background-image: none; background-color: %(ac)s; color: %(on)s; border-color: %(ac)s; } button.destructive-action, button.destructive-action:hover, button.destructive-action:active, headerbar button.destructive-action { background-image: none; background-color: #b3413a; color: #fff; border-color: #b3413a; } button.suggested-action:disabled, button.destructive-action:disabled { background-image: none; background-color: %(bg)s; color: %(dim)s; border-color: %(ln)s; }
entry, spinbutton, spinbutton:not(.vertical), textview border { background-image: none; background-color: %(sf)s; border: 1px solid %(ln)s; border-radius: 4px; color: %(fg)s; caret-color: %(ac)s; } entry:focus, spinbutton:focus, .linked:not(.vertical) > entry:focus { border-color: %(ac)s; box-shadow: none; } entry:disabled, spinbutton:disabled { background-image: none; background-color: %(bg)s; color: %(dim)s; border-color: %(ln)s; } .path-bar-container entry { background-color: %(sf)s; }
.view, iconview, treeview.view, textview text, textview.view text, list, .content-view { background-color: %(sf)s; color: %(fg)s; } row { background-image: none; } row:hover { background-color: %(up)s; }
.view:selected, iconview:selected, treeview.view:selected, row:selected, textview text selection, entry selection, label selection, .view text selection, flowboxchild:selected, .view:selected:focus, iconview:selected:focus, treeview.view:selected:focus, row:selected:focus, textview text selection:focus, entry selection:focus, label selection:focus, .view text selection:focus, flowboxchild:selected:focus { background-image: none; background-color: %(sel)s; color: %(selfg)s; } treeview.view header button { background-color: %(bg)s; border: none; border-bottom: 1px solid %(ln)s; border-radius: 0; color: %(dim)s; }
iconview:selected, .standard-view .view:selected, iconview:selected:focus, .standard-view .view:selected:focus { background-image: image(%(sel)s); background-color: %(tint)s; }
iconview:active, .standard-view .view:active { background-image: image(%(sf)s); background-color: %(tint)s; }
.sidebar, .sidebar .view, .sidebar treeview.view, .sidebar list, placessidebar, .shortcuts-pane .view { background-color: %(bg)s; } .sidebar .view:selected, .sidebar treeview.view:selected { background-color: %(up)s; color: %(fg)s; } row:selected label, row:selected image, flowboxchild:selected label { color: %(selfg)s; } placessidebar row:selected { background-color: %(up)s; } placessidebar row:selected label, placessidebar row:selected image { color: %(fg)s; } separator, paned > separator { background-color: %(ln)s; background-image: none; }
notebook > header { background-color: %(bg)s; border-color: %(ln)s; } notebook > header tab { border-radius: 0; color: %(dim)s; } notebook > header tab:checked, notebook > header.top > tabs > tab:checked { color: %(fg)s; box-shadow: inset 0 -2px %(ac)s; background-color: %(sf)s; } notebook > header.top > tabs > tab:hover:not(:checked) { box-shadow: none; background-color: %(up)s; } notebook > stack, notebook > stack:not(:only-child) { background-color: %(sf)s; }
scrollbar, scrollbar trough { background-color: transparent; border: none; } scrollbar slider { background-color: %(ln)s; border: 2px solid transparent; border-radius: 6px; min-width: 6px; min-height: 6px; } scrollbar.vertical slider { min-height: 30px; } scrollbar.horizontal slider { min-width: 30px; } scrollbar slider:hover { background-color: %(dim)s; }
scale trough, progressbar trough, levelbar trough { background-image: none; background-color: %(up)s; border: none; } scale highlight, progressbar progress { background-image: none; background-color: %(ac)s; border: none; } scale slider { background-image: none; background-color: %(fg)s; border: none; }
switch { background-image: none; background-color: %(up)s; border: 1px solid %(ln)s; } switch:checked { background-color: %(ac)s; border-color: %(ac)s; } switch slider { background-image: none; background-color: %(fg)s; border: none; } check, radio { background-image: none; background-color: %(sf)s; border: 1px solid %(dim)s; color: %(on)s; } check:checked, radio:checked { background-image: none; background-color: %(ac)s; border-color: %(ac)s; color: %(on)s; }
tooltip, tooltip.background { background-color: %(up)s; border: 1px solid %(ln)s; border-radius: 4px; color: %(fg)s; } tooltip * { background-color: transparent; color: %(fg)s; } tooltip decoration, tooltip decoration:backdrop { background: none; border: none; box-shadow: none; } frame > border, .frame { border-color: %(ln)s; } infobar { background-color: %(up)s; }
'''
# Adwaita has its own, stronger colours for windows that aren't in front. Every rule of ours says it for both.
def both(css):
    def one(m):
        l = [x.strip() for x in re.split(r',(?![^(]*\))', m[1])]
        return '\n' + ', '.join(l + [x + ':backdrop' for x in l if x != '*' and 'backdrop' not in x and not x.startswith('tooltip')]) + ' {' + m[2] + '}'
    return re.sub(r'([^{}@;]+)\{([^{}]*)\}', one, css)
for n, p in P.items():
    d = f'{R}/usr/share/themes/{n}'; os.makedirs(d + '/gtk-3.0', exist_ok=True); open(d + '/gtk-3.0/gtk.css', 'w').write(both(C % p))
    open(d + '/index.theme', 'w').write(f'[Desktop Entry]\nType=X-GNOME-Metatheme\nName={n}\n[X-GNOME-Metatheme]\nGtkTheme={n}\nIconTheme=Papirus-Dark\n')

def ridge(r, y, amp, n, rough):
    pts = [y + r.uniform(-amp, amp) * .4, y + r.uniform(-amp, amp) * .4]
    a = amp
    while len(pts) < n:
        q = []
        for i in range(len(pts) - 1): q += [pts[i], (pts[i] + pts[i + 1]) / 2 + r.uniform(-a, a)]
        pts = q + [pts[-1]]; a *= rough
    return [(i * 2560 / (len(pts) - 1), v) for i, v in enumerate(pts)]
def bolt(r, x, y, y2, w, out, sp=70):
    p = [(x, y)]
    while y < y2:
        y += r.uniform(22, 58); x += r.uniform(-sp, sp) * .55; p.append((x, min(y, y2)))
        if w > 2 and r.random() < .16: bolt(r, x, y, y + r.uniform(120, 300), w * .45, out, 95)
    out.append((w, p))
def wall(name, sky, cols, line, seed, moon):
    r = random.Random(seed); s = [f'<svg xmlns="http://www.w3.org/2000/svg" width="2560" height="1440"><rect width="2560" height="1440" fill="{sky}"/>']
    if moon: s.append(f'<circle cx="{moon[0]}" cy="{moon[1]}" r="{moon[2]}" fill="{moon[3]}"/>')
    b = []
    if line: bolt(r, 1730, -10, 860, 5, b)
    for i, c in enumerate(cols):
        if i == 1: s += [f'<polyline points="{" ".join(f"{x:.0f},{y:.0f}" for x, y in p)}" fill="none" stroke="{line}" stroke-width="{w:.1f}" stroke-linejoin="round" stroke-linecap="round"/>' for w, p in b]
        t = ridge(r, 800 + i * 118, 175 - i * 21, 260, .54); s.append(f'<polygon points="0,1440 {" ".join(f"{x:.0f},{y:.0f}" for x, y in t)} 2560,1440" fill="{c}"/>')
    s.append('</svg>'); d = f'{R}/usr/share/backgrounds/thunder'; os.makedirs(d, exist_ok=True); open(f'{d}/{name}.svg', 'w').write('\n'.join(s))
wall('ridge', '#20252f', ['#282e3a', '#242a35', '#1e232c', '#191d25', '#14171d'], '#f2b63c', 11, None)
wall('dawn', '#d9d6cd', ['#c3c3bf', '#a9aeb0', '#8b949b', '#6b7680', '#4d5862'], None, 5, (1850, 470, 92, '#efe9d8'))
wall('dusk', '#2b2a3a', ['#3a3648', '#312e40', '#292637', '#211f2d', '#181722'], None, 23, (640, 420, 70, '#e8b96a'))
wall('pine', '#1d2a28', ['#263634', '#20302d', '#1a2825', '#15201e', '#101917'], None, 31, None)
