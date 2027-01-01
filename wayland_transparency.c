// https://github.com/AprilTheFool
//
// wayland-transparency: a Sunbird native library that lets Discord Phoenix's window be
// transparent on Wayland, so a theme's translucent background colours show the desktop.
//
// GPUI (Phoenix's UI toolkit) makes its window opaque in two ways. This undoes both, in
// Discord's main process only:
//   1. Vulkan: the swapchain is created with COMPOSITE_ALPHA_OPAQUE, so the compositor gets
//      buffers without alpha. vkCreateSwapchainKHR is wrapped to ask for PRE_MULTIPLIED
//      instead, falling back to opaque if the driver refuses.
//   2. Wayland: the whole surface is marked opaque with wl_surface.set_opaque_region. That
//      request's region is replaced with an empty one.
//
// Hooks go through Sunbird's hook API and come off when the plugin is turned off.
// sunbird_native_early installs them before Discord creates its window, which Sunbird does
// from the next start after the plugin first loads. wgpu keeps the swapchain wrapper it was
// given even after unload (the library stays mapped), so the wrapper stays valid and just
// passes calls through once switched off.

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan_core.h>
#include <wayland-client-core.h>
#include <wayland-util.h>

#define EXPORT __attribute__((visibility("default")))

// The leading fields of Sunbird's `Api` (crates/runtime/src/native.rs, ABI version 1).
// Only these are used; the real struct continues after them.
typedef struct {
   uint32_t version;
   uintptr_t context;
   void (*log)(uintptr_t context, uint32_t level, const uint8_t *text, size_t len);
   int32_t (*hook)(uintptr_t context, void *target, void *detour, void **original);
} Api;

enum { LOG_ERROR = 0, LOG_WARN = 1, LOG_INFO = 2 };

static uintptr_t g_context;
static void (*g_log)(uintptr_t, uint32_t, const uint8_t *, size_t);
static int32_t (*g_hook)(uintptr_t, void *, void *, void **);
static int g_hooked;
static volatile int g_active;  // cleared on unload: pass everything through

static void say(uint32_t level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(uint32_t level, const char *fmt, ...) {
   if (!g_log) return;
   char buf[512];
   va_list ap;
   va_start(ap, fmt);
   int n = vsnprintf(buf, sizeof buf, fmt, ap);
   va_end(ap);
   if (n < 0) return;
   if ((size_t)n >= sizeof buf) n = sizeof buf - 1;
   g_log(g_context, level, (const uint8_t *)buf, (size_t)n);
}

// ---- Vulkan ------------------------------------------------------------------------------

// The driver's vkCreateSwapchainKHR for each device.
#define MAX_DEVICES 8
static struct { VkDevice device; PFN_vkCreateSwapchainKHR fn; } g_swap[MAX_DEVICES];
static PFN_vkCreateSwapchainKHR g_swap_any;

static PFN_vkGetDeviceProcAddr real_gdpa;
static PFN_vkGetInstanceProcAddr real_gipa;

static void remember(VkDevice device, PFN_vkCreateSwapchainKHR fn) {
   if (!g_swap_any) g_swap_any = fn;
   if (!device) return;
   for (int i = 0; i < MAX_DEVICES; i++) {
      if (g_swap[i].device == device || !g_swap[i].device) {
         g_swap[i].device = device;
         g_swap[i].fn = fn;
         return;
      }
   }
}

static PFN_vkCreateSwapchainKHR lookup(VkDevice device) {
   for (int i = 0; i < MAX_DEVICES && g_swap[i].device; i++)
      if (g_swap[i].device == device) return g_swap[i].fn;
   return g_swap_any;
}

static VKAPI_ATTR VkResult VKAPI_CALL my_create_swapchain(VkDevice device,
                                                          const VkSwapchainCreateInfoKHR *info,
                                                          const VkAllocationCallbacks *alloc,
                                                          VkSwapchainKHR *out) {
   PFN_vkCreateSwapchainKHR real = lookup(device);
   if (!real) return VK_ERROR_INITIALIZATION_FAILED;
   if (g_active && info && info->compositeAlpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
      VkSwapchainCreateInfoKHR copy = *info;
      copy.compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
      VkResult r = real(device, &copy, alloc, out);
      if (r == VK_SUCCESS) {
         say(LOG_INFO, "swapchain %ux%u created with pre-multiplied alpha",
             info->imageExtent.width, info->imageExtent.height);
         return r;
      }
      say(LOG_WARN, "pre-multiplied swapchain refused (VkResult %d), keeping it opaque", r);
   }
   return real(device, info, alloc, out);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL my_gdpa(VkDevice device, const char *name) {
   PFN_vkVoidFunction r = real_gdpa(device, name);
   if (r && name && strcmp(name, "vkCreateSwapchainKHR") == 0) {
      remember(device, (PFN_vkCreateSwapchainKHR)r);
      return (PFN_vkVoidFunction)my_create_swapchain;
   }
   return r;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL my_gipa(VkInstance instance, const char *name) {
   PFN_vkVoidFunction r = real_gipa(instance, name);
   if (r && name && strcmp(name, "vkCreateSwapchainKHR") == 0) {
      remember(NULL, (PFN_vkCreateSwapchainKHR)r);
      return (PFN_vkVoidFunction)my_create_swapchain;
   }
   return r;
}

// ---- Wayland -----------------------------------------------------------------------------

typedef struct wl_proxy *(*marshal_array_flags_fn)(struct wl_proxy *, uint32_t,
                                                   const struct wl_interface *, uint32_t,
                                                   uint32_t, union wl_argument *);
static marshal_array_flags_fn real_marshal;
static const char *(*get_class)(struct wl_proxy *);

#define WL_SURFACE_SET_OPAQUE_REGION 4

// Every request libwayland sends ends up here, including the variadic wl_proxy_marshal_flags.
static struct wl_proxy *my_marshal(struct wl_proxy *proxy, uint32_t opcode,
                                   const struct wl_interface *interface, uint32_t version,
                                   uint32_t flags, union wl_argument *args) {
   if (g_active && opcode == WL_SURFACE_SET_OPAQUE_REGION && proxy && args && get_class) {
      const char *cls = get_class(proxy);
      if (cls && strcmp(cls, "wl_surface") == 0) args[0].o = NULL;  // empty opaque region
   }
   return real_marshal(proxy, opcode, interface, version, flags, args);
}

// ---- setup -------------------------------------------------------------------------------

// Only Discord's main process: CEF's helpers share the preload but draw no window of their own.
static int main_process(void) {
   char buf[4096];
   FILE *f = fopen("/proc/self/cmdline", "rb");
   if (!f) return 0;
   size_t n = fread(buf, 1, sizeof buf - 1, f);
   fclose(f);
   buf[n] = 0;
   const char *exe = strrchr(buf, '/');
   exe = exe ? exe + 1 : buf;
   if (strcmp(exe, "discord-phoenix") != 0) return 0;
   for (size_t i = strlen(buf) + 1; i < n; i += strlen(buf + i) + 1)
      if (strncmp(buf + i, "--type=", 7) == 0 || strcmp(buf + i, "--webview-cef-host") == 0)
         return 0;
   return 1;
}

static int hook_symbol(void *lib, const char *name, void *detour, void **original) {
   void *target = dlsym(lib, name);
   if (!target) {
      say(LOG_ERROR, "%s not found", name);
      return -1;
   }
   int32_t r = g_hook(g_context, target, detour, original);
   if (r != 0) say(LOG_ERROR, "hooking %s failed (%d)", name, r);
   return r == 0 ? 0 : -1;
}

static int setup(const Api *api, const char *when) {
   g_context = api->context;
   g_log = api->log;
   g_hook = api->hook;
   if (api->version != 1) {
      say(LOG_ERROR, "Sunbird native ABI %u, built for 1", api->version);
      return 1;
   }
   if (g_hooked) return 0;  // early setup already hooked this run
   if (!main_process()) return 0;

   // Discord loads both anyway; loading them now lets the hooks go in before its window exists.
   void *vk = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
   void *wl = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
   if (!vk || !wl) {
      say(LOG_ERROR, "couldn't load %s", !vk ? "libvulkan.so.1" : "libwayland-client.so.0");
      return 2;
   }
   get_class = (const char *(*)(struct wl_proxy *))dlsym(wl, "wl_proxy_get_class");

   int bad = 0;
   bad |= hook_symbol(vk, "vkGetDeviceProcAddr", (void *)my_gdpa, (void **)&real_gdpa);
   bad |= hook_symbol(vk, "vkGetInstanceProcAddr", (void *)my_gipa, (void **)&real_gipa);
   bad |= hook_symbol(wl, "wl_proxy_marshal_array_flags", (void *)my_marshal,
                      (void **)&real_marshal);
   if (bad) return 3;  // Sunbird takes off whatever did go in
   g_hooked = 1;
   g_active = 1;
   say(LOG_INFO, "hooked Vulkan and Wayland (%s)", when);
   return 0;
}

EXPORT int32_t sunbird_native_early(const Api *api) { return setup(api, "early"); }

EXPORT int32_t sunbird_native_init(const Api *api) {
   return setup(api, "takes effect after a restart");
}

EXPORT void sunbird_native_unload(void) {
   // Sunbird has removed the hooks. Keep the saved driver functions: wgpu may still call
   // the wrapper it was given.
   g_hooked = 0;
   g_active = 0;
}
