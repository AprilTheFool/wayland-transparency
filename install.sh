#!/bin/sh
# https://github.com/AprilTheFool
#
# Builds wayland_transparency.so, copies it into Sunbird's native folder, writes
# wayland-transparency.js with its hash for installing in Sunbird, and copies the
# Transparent Dark theme into Sunbird's themes folder.
set -eu
cd "$(dirname "$0")"

native="${XDG_DATA_HOME:-$HOME/.local/share}/discord-phoenix/sunbird/native"
if [ ! -d "${native%/native}" ]; then
   echo "Sunbird's data folder ${native%/native} doesn't exist: install Sunbird and start it once." >&2
   exit 1
fi

"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -fPIC -shared -fvisibility=hidden \
   -o wayland_transparency.so wayland_transparency.c -ldl
sha=$(sha256sum wayland_transparency.so | cut -d' ' -f1)
mkdir -p "$native"
cp wayland_transparency.so "$native/$sha.so"
sed "s/@SHA256@/$sha/" wayland-transparency.js.in > wayland-transparency.js
mkdir -p "${native%/native}/themes"
cp transparent-dark.theme.css "${native%/native}/themes/"

echo "Library: $native/$sha.so"
echo "Plugin:  $PWD/wayland-transparency.js"
echo "Theme:   ${native%/native}/themes/transparent-dark.theme.css"
echo "Install the plugin in Discord: Settings -> Sunbird -> install from file, then restart Discord."
echo "Then pick Transparent Dark in Sunbird -> Themes."
