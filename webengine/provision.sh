#!/usr/bin/env bash
# Sets up the engine's Debian VM (run as root; vm.sh setup does it): Firefox, Xvfb,
# PulseAudio, the engine service, and fonts so pages look like they do on Windows.
# Safe to run again. DRM needs Widevine, which means an x86-64 machine.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
SRC=/opt/boltweb

# contrib, for the core fonts' installer
if ! grep -q "contrib" /etc/apt/sources.list.d/debian.sources; then
    sed -i 's/^Components: main$/Components: main contrib/' /etc/apt/sources.list.d/debian.sources
fi
apt-get update -q
apt-get install -y -q --no-install-recommends ca-certificates curl gnupg unzip

# Firefox, the current release, from Mozilla
install -d -m 0755 /etc/apt/keyrings
curl -fsSL https://packages.mozilla.org/apt/repo-signing-key.gpg -o /etc/apt/keyrings/packages.mozilla.org.asc
echo "deb [signed-by=/etc/apt/keyrings/packages.mozilla.org.asc] https://packages.mozilla.org/apt mozilla main" \
    > /etc/apt/sources.list.d/mozilla.list
printf 'Package: *\nPin: origin packages.mozilla.org\nPin-Priority: 1000\n' > /etc/apt/preferences.d/mozilla

echo "ttf-mscorefonts-installer msttcorefonts/accepted-mscorefonts-eula select true" | debconf-set-selections
apt-get update -q
apt-get install -y -q --no-install-recommends \
    firefox xvfb xauth x11-xserver-utils dbus-x11 libpci3 libegl1 libgl1 libgles2 \
    libavcodec61 \
    python3 python3-xlib python3-av python3-numpy python3-websockets \
    pulseaudio pulseaudio-utils \
    fontconfig ttf-mscorefonts-installer fonts-liberation fonts-crosextra-carlito \
    fonts-crosextra-caladea fonts-cascadia-code fonts-noto-color-emoji fonts-noto-cjk xcursor-themes
if [ ! -f /usr/local/share/fonts/selawik/selawk.ttf ]; then
    tmp=$(mktemp -d)
    curl -fsSL -o "$tmp/s.zip" https://github.com/microsoft/Selawik/releases/download/1.01/Selawik_Release.zip
    mkdir -p /usr/local/share/fonts/selawik
    unzip -q -o -j "$tmp/s.zip" '*.ttf' -d /usr/local/share/fonts/selawik
    rm -rf "$tmp"
fi
install -m 644 "$SRC/fonts.conf" /etc/fonts/local.conf
fc-cache -f >/dev/null

# The engine
id boltweb >/dev/null 2>&1 || useradd -m -s /bin/bash boltweb
touch /var/log/boltweb.log && chown boltweb: /var/log/boltweb.log
install -m 644 "$SRC/boltweb.service" /etc/systemd/system/boltweb.service
systemctl daemon-reload
systemctl enable boltweb
systemctl restart boltweb
firefox --version
echo "provisioned"
