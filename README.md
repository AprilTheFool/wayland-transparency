# wayland-transparency

A [Sunbird](https://github.com/sunbird-tools/sunbird) plugin that makes Discord Phoenix's window transparent on Wayland, so a theme with translucent background colours shows the desktop behind it. Includes **Transparent Dark**, a theme with an opacity slider.

Phoenix's window is opaque even when its colours aren't. This native plugin asks Vulkan for a swapchain with alpha and drops the window's opaque region, in Discord's main process only.

Tested on Hyprland with an NVIDIA GPU.

## Install

Needs Sunbird on Linux (Wayland), a C compiler, and Vulkan and Wayland headers (`gcc vulkan-headers wayland` on Arch, `build-essential libvulkan-dev libwayland-dev` on Debian/Ubuntu).

```sh
git clone https://github.com/AprilTheFool/wayland-transparency
cd wayland-transparency
./install.sh
```

1. In Discord, open **Settings → Sunbird**, install `wayland-transparency.js` from a file, and turn it on.
2. Accept the native code dialog, then restart Discord when asked.
3. In **Sunbird → Themes**, pick **Transparent Dark**. Its gear sets the background opacity (default 0.9).

`install.sh` puts the theme in Sunbird's themes folder. To use your own theme instead, make its window background colours `transparent` and paint the tint once with a Sunbird element rule, as `transparent-dark.theme.css` does:

```css
#workspace { background: rgba(0,0,0, var(--param-opacity)); }
```

Giving the background colours alpha directly also works, but Phoenix paints them on several nested panels, so the alpha stacks and the chat and sidebar come out darker than the title bar and server list.

After rebuilding, run `./install.sh` again and reinstall the `.js` file: the plugin pins the library's hash.
