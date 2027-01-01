#!/bin/sh
# https://github.com/AprilTheFool
#
# Builds wayland_transparency.so, copies it into Sunbird's native folder, and writes
# wayland-transparency.js with its hash for installing in Sunbird.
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

echo "Library: $native/$sha.so"
echo "Plugin:  $PWD/wayland-transparency.js"
echo "Install the plugin in Discord: Settings -> Sunbird -> install from file, then restart Discord."
