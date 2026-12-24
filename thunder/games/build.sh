#!/bin/bash
# Xash3D FWGS, Half-Life's game code and FWGS's Counter-Strike client, for amd64. Runs in the build VM; out: ~/w/layer-games
set -e
XASH=11ed246c885d710ca1682370c66ee6594ac2d25a; CS16=ba5549fe32ce0fd94630a582401fc5b2c76f3f23; HLSDK=b562490665c48d273f352d62228577cd003c4d92
command -v cmake > /dev/null || sudo apt-get -qq -y install cmake > /dev/null
S=$HOME/w/sdk; O=$HOME/w/layer-games; G=/usr/lib/thunder/games/xash; mkdir -p ~/src; cd ~/src; T=x86_64-linux-gnu
export PKG_CONFIG_SYSROOT_DIR=$S PKG_CONFIG_LIBDIR=$S/usr/lib/$T/pkgconfig:$S/usr/share/pkgconfig PKGCONFIG=pkg-config
export CC="$T-gcc" CXX="$T-g++" AR=$T-ar STRIP=$T-strip CFLAGS="--sysroot=$S -O2" CXXFLAGS="--sysroot=$S -O2" LINKFLAGS="--sysroot=$S -Wl,-rpath-link,$S/usr/lib/$T" LDFLAGS="--sysroot=$S -Wl,-rpath-link,$S/usr/lib/$T"
get() { [ -d $1 ] || git clone -q https://github.com/FWGS/$1; (cd $1; git checkout -q -f $2; git submodule -q update --init --recursive); }
get xash3d-fwgs $XASH & get cs16-client $CS16 & get hlsdk-portable $HLSDK & wait
sudo rm -rf $O; mkdir -p $O
# Teach the engine to hand its frames to Wayland itself; see wlshm.h
H=$(cd "$(dirname "$0")" && pwd); [ -f "$H/wlshm.h" ] || H=/tmp/th/games; cp "$H/wlshm.h" xash3d-fwgs/engine/platform/sdl2/
python3 - <<'P'
f = 'xash3d-fwgs/engine/platform/sdl2/vid_sdl2.c'; s = open(f).read()
def put(after, what):
    global s; assert s.count(after) == 1, after; s = s.replace(after, after + what)
put('} sw;\n', '#include "wlshm.h"\n')
put('\tsw.height = height;\n', '\tif( !sw.renderer && WLS_Create( width, height )) { *bpp = 4; *stride = width; *r = 0xFF0000; *g = 0xFF00; *b = 0xFF; return true; }\n')
put('void *SW_LockBuffer( void )\n{\n', '\tif( wls.on ) return WLS_Lock();\n')
put('void SW_UnlockBuffer( void )\n{\n', '\tif( wls.on ) { WLS_Flip(); return; }\n')
open(f, 'w').write(s)
f = 'xash3d-fwgs/engine/wscript'; s = open(f).read()
a = "\t\tif not conf.env.HAVE_SDL2:\n"; assert s.count(a) == 1; s = s.replace(a, "\t\tconf.check_cfg(package='wayland-client', uselib_store='WLC', args='--cflags --libs')\n" + a)
a = "libs += ['SDL%d' % bld.env.XASH_SDL]"; assert s.count(a) == 1; s = s.replace(a, "libs += ['SDL%d' % bld.env.XASH_SDL, 'WLC']")
open(f, 'w').write(s)
P
( cd xash3d-fwgs; python3 ./waf configure -T release -8 --enable-bundled-deps --disable-werror --enable-soft --prefix=$G > /tmp/xash.log 2>&1 && python3 ./waf build -j4 >> /tmp/xash.log 2>&1 && python3 ./waf install --destdir=$O >> /tmp/xash.log 2>&1 || { echo xash; grep -iE ' error|error:|not found' /tmp/xash.log | head -20; tail -5 /tmp/xash.log; } ) &
( cd hlsdk-portable; python3 ./waf configure -T release -8 --prefix=/ > /tmp/hl.log 2>&1 && python3 ./waf build -j2 >> /tmp/hl.log 2>&1 && python3 ./waf install --destdir=$O$G >> /tmp/hl.log 2>&1 || { echo hlsdk; grep -iE 'error|not found' /tmp/hl.log | head; tail -5 /tmp/hl.log; } ) &
( cd cs16-client; unset CC CXX CFLAGS CXXFLAGS LDFLAGS; cmake -S . -B build -G Ninja -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_C_COMPILER=$T-gcc -DCMAKE_CXX_COMPILER=$T-g++ -DCMAKE_SYSROOT=$S -DCMAKE_FIND_ROOT_PATH=$S -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$O$G -DMAINUI_USE_STB=ON > /tmp/cs.log 2>&1 && ninja -j2 -C build >> /tmp/cs.log 2>&1 && cmake --install build >> /tmp/cs.log 2>&1 || { echo cs16; grep -iE 'error|FAILED' /tmp/cs.log | head; tail -5 /tmp/cs.log; } ) &
wait; find $O -type f \( -name '*.so' -o -name xash3d \) | xargs -n1 $T-strip --strip-unneeded 2>/dev/null || true
C=$O$G/cstrike; mkdir -p $C/addons; cp -r cs16-client/3rdparty/yapb/cfg/addons/yapb $C/addons/
# The extras come with bot voices lifted from Condition Zero. Those are Valve's, so they stay out; YaPB doesn't need them.
python3 - $C/extras.pk3 <<'P'
import sys, zipfile, os
p = sys.argv[1]; a = zipfile.ZipFile(p); b = zipfile.ZipFile(p + '.n', 'w', zipfile.ZIP_DEFLATED)
for i in a.infolist():
    if not i.filename.lower().startswith(('sound/', 'bot')): b.writestr(i, a.read(i))
b.close(); os.replace(p + '.n', p)
P
sudo chown -R root:root $O; find $O -name '*.so' -o -name 'xash3d*' | sort; du -sh $O
