// What a graphics card drew, into a window. Our kernel can't pass a picture from the card's memory straight to the desktop yet, so this sits between a game and
// NVIDIA's Vulkan, answers everything about windows itself, and copies each finished frame into memory the desktop can read. Any other card never notices.
#define VK_USE_PLATFORM_WAYLAND_KHR
#define VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "window.h"
#define EXPORT __attribute__((visibility("default")))
#define MOST 8

// ---- who's who. The loader puts the same pointer in front of everything that belongs together
struct inst { void *key; VkInstance i; PFN_vkGetInstanceProcAddr get;
#define I(X) X(DestroyInstance) X(CreateDevice) X(EnumerateDeviceExtensionProperties) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceFeatures2) X(GetPhysicalDeviceFeatures2KHR) \
    X(CreateWaylandSurfaceKHR) X(CreateXcbSurfaceKHR) X(CreateXlibSurfaceKHR) X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) X(GetPhysicalDeviceSurfacePresentModesKHR) \
    X(GetPhysicalDeviceSurfaceCapabilities2KHR) X(GetPhysicalDeviceSurfaceFormats2KHR) X(GetPhysicalDevicePresentRectanglesKHR) X(GetPhysicalDeviceWaylandPresentationSupportKHR) X(GetPhysicalDeviceXcbPresentationSupportKHR) X(GetPhysicalDeviceXlibPresentationSupportKHR)
#define X(n) PFN_vk##n n;
    I(X)
#undef X
    struct inst *next; };
struct line { VkQueue q; uint32_t fam; pthread_mutex_t m; struct line *next; };
struct dev { void *key; VkDevice d; VkPhysicalDevice pd; struct inst *in; PFN_vkGetDeviceProcAddr get; PFN_vkSetDeviceLoaderData mark; int ours; struct line *lines, *first; VkPhysicalDeviceMemoryProperties mp;
#define D(X) X(DestroyDevice) X(GetDeviceQueue) X(GetDeviceQueue2) X(QueueSubmit) X(QueueSubmit2) X(QueueSubmit2KHR) X(QueueBindSparse) X(QueueWaitIdle) X(DeviceWaitIdle) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
    X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(InvalidateMappedMemoryRanges) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) \
    X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(AcquireNextImage2KHR) X(QueuePresentKHR) X(GetDeviceGroupPresentCapabilitiesKHR) X(GetDeviceGroupSurfacePresentModesKHR)
#define X(n) PFN_vk##n n;
    D(X)
#undef X
    struct dev *next; };
struct surf { VkSurfaceKHR h; struct place at; int fake; struct surf *next; };
static struct inst *insts; static struct dev *devs; static struct surf *surfs; static pthread_mutex_t all = PTHREAD_MUTEX_INITIALIZER;
#define KEY(o) (*(void **)(o))
#define FIND(type, list, cond) ({ pthread_mutex_lock(&all); type *it = list; while (it && !(cond)) it = it->next; pthread_mutex_unlock(&all); it; })
static struct inst *in_of(void *o) { void *k = KEY(o); return FIND(struct inst, insts, it->key == k); }
static struct dev *dev_of(void *o) { void *k = KEY(o); return FIND(struct dev, devs, it->key == k); }
static struct surf *surf_of(VkSurfaceKHR h) { return FIND(struct surf, surfs, it->h == h); }
static struct line *line_of(struct dev *d, VkQueue q) { return FIND(struct line, d->lines, it->q == q); }
#define ADD(list, o) do { pthread_mutex_lock(&all); (o)->next = list; list = (o); pthread_mutex_unlock(&all); } while (0)
#define CUT(type, list, o) do { pthread_mutex_lock(&all); for (type **p = &list; *p; p = &(*p)->next) if (*p == (o)) { *p = (o)->next; break; } pthread_mutex_unlock(&all); } while (0)
static int forced(void) { const char *e = getenv("THUNDER_PRESENT"); return e && *e == '1'; }
#ifdef TRYOUT      // only for tests: programs that turn the CPU down see a card
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties *p) { in_of(pd)->GetPhysicalDeviceProperties(pd, p); p->deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU; }
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p) { struct inst *in = in_of(pd); ((PFN_vkGetPhysicalDeviceProperties2)in->get(in->i, "vkGetPhysicalDeviceProperties2"))(pd, p); p->properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU; }
#endif
static int ours(struct inst *in, VkPhysicalDevice pd) { VkPhysicalDeviceProperties p; in->GetPhysicalDeviceProperties(pd, &p); return p.vendorID == 0x10DE || forced(); }

// ---- instance
static VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *o) {
    VkLayerInstanceCreateInfo *l = (void *)ci->pNext; while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO)) l = (void *)l->pNext; if (!l) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr get = l->u.pLayerInfo->pfnNextGetInstanceProcAddr; l->u.pLayerInfo = l->u.pLayerInfo->pNext; PFN_vkCreateInstance make = (PFN_vkCreateInstance)get(0, "vkCreateInstance"); if (!make) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = make(ci, a, o); if (r) return r; struct inst *in = calloc(1, sizeof *in); if (!in) return VK_ERROR_OUT_OF_HOST_MEMORY; in->key = KEY(*o); in->i = *o; in->get = get;
#define X(n) in->n = (PFN_vk##n)get(*o, "vk" #n);
    I(X)
#undef X
    ADD(insts, in); return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance i, const VkAllocationCallbacks *a) { if (!i) return; struct inst *in = in_of(i); in->DestroyInstance(i, a); CUT(struct inst, insts, in); free(in); }

// ---- windows. If the driver below doesn't want one, it still counts here
static VkResult surface(VkResult r, VkSurfaceKHR *o, struct place at) { struct surf *s = calloc(1, sizeof *s); if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY; if (r) { s->fake = 1; *o = (VkSurfaceKHR)(uintptr_t)s; } s->h = *o; s->at = at; ADD(surfs, s); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL CreateWaylandSurfaceKHR(VkInstance i, const VkWaylandSurfaceCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSurfaceKHR *o) { struct inst *in = in_of(i); return surface(in->CreateWaylandSurfaceKHR(i, ci, a, o), o, (struct place){ .dpy = ci->display, .sf = ci->surface }); }
static VKAPI_ATTR VkResult VKAPI_CALL CreateXcbSurfaceKHR(VkInstance i, const VkXcbSurfaceCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSurfaceKHR *o) { struct inst *in = in_of(i); return surface(in->CreateXcbSurfaceKHR(i, ci, a, o), o, (struct place){ .win = ci->window }); }
static VKAPI_ATTR VkResult VKAPI_CALL CreateXlibSurfaceKHR(VkInstance i, const VkXlibSurfaceCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSurfaceKHR *o) {
    struct inst *in = in_of(i); struct place at = { .win = (uint32_t)ci->window }; char *(*name)(Display *) = dlsym(RTLD_DEFAULT, "XDisplayString"); if (name) strncpy(at.name, name(ci->dpy), sizeof at.name - 1); return surface(in->CreateXlibSurfaceKHR(i, ci, a, o), o, at);
}
static VKAPI_ATTR void VKAPI_CALL DestroySurfaceKHR(VkInstance i, VkSurfaceKHR h, const VkAllocationCallbacks *a) { struct inst *in = in_of(i); struct surf *s = h ? surf_of(h) : 0; if (!s || !s->fake) in->DestroySurfaceKHR(i, h, a); if (s) { CUT(struct surf, surfs, s); free(s); } }

// ---- what the card can do, as far as windows go
static const VkSurfaceFormatKHR fm[] = { { VK_FORMAT_B8G8R8A8_UNORM, 0 }, { VK_FORMAT_B8G8R8A8_SRGB, 0 }, { VK_FORMAT_R8G8B8A8_UNORM, 0 }, { VK_FORMAT_R8G8B8A8_SRGB, 0 } };
static const VkPresentModeKHR pm[] = { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR };
#define LIST(src, n, o, COPY) do { uint32_t have = sizeof(src) / sizeof *(src); if (!(o)) { *(n) = have; return VK_SUCCESS; } uint32_t k = *(n) < have ? *(n) : have; for (uint32_t i = 0; i < k; i++) { COPY; } *(n) = k; return k < have ? VK_INCOMPLETE : VK_SUCCESS; } while (0)
static VkResult caps(struct surf *s, VkSurfaceCapabilitiesKHR *c) {
    uint32_t w = 0, h = 0; if (!s->at.sf && !place_size(&s->at, &w, &h)) return VK_ERROR_SURFACE_LOST_KHR;
    *c = (VkSurfaceCapabilitiesKHR){ 2, MOST, { ~0u, ~0u }, { 1, 1 }, { 16384, 16384 }, 1, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR | (s->at.sf ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR : 0),
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT };
    if (!s->at.sf) c->currentExtent = c->minImageExtent = c->maxImageExtent = (VkExtent2D){ w, h }; return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice pd, uint32_t f, VkSurfaceKHR h, VkBool32 *o) {
    struct inst *in = in_of(pd); struct surf *s = surf_of(h); if (!s || !ours(in, pd)) { if (s && s->fake) { *o = VK_FALSE; return VK_SUCCESS; } return in->GetPhysicalDeviceSurfaceSupportKHR(pd, f, h, o); }
    VkQueueFamilyProperties q[32]; uint32_t n = 32; in->GetPhysicalDeviceQueueFamilyProperties(pd, &n, q); *o = f < n && q[f].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT); return VK_SUCCESS;
}
#define MINE struct inst *in = in_of(pd); struct surf *s = surf_of(h); if (!s || !ours(in, pd))
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice pd, VkSurfaceKHR h, VkSurfaceCapabilitiesKHR *c) { MINE return s && s->fake ? VK_ERROR_SURFACE_LOST_KHR : in->GetPhysicalDeviceSurfaceCapabilitiesKHR(pd, h, c); return caps(s, c); }
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice pd, const VkPhysicalDeviceSurfaceInfo2KHR *i, VkSurfaceCapabilities2KHR *c) { VkSurfaceKHR h = i->surface; MINE return s && s->fake ? VK_ERROR_SURFACE_LOST_KHR : in->GetPhysicalDeviceSurfaceCapabilities2KHR(pd, i, c); return caps(s, &c->surfaceCapabilities); }
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice pd, VkSurfaceKHR h, uint32_t *n, VkSurfaceFormatKHR *o) { MINE return s && s->fake ? VK_ERROR_SURFACE_LOST_KHR : in->GetPhysicalDeviceSurfaceFormatsKHR(pd, h, n, o); LIST(fm, n, o, o[i] = fm[i]); }
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormats2KHR(VkPhysicalDevice pd, const VkPhysicalDeviceSurfaceInfo2KHR *f, uint32_t *n, VkSurfaceFormat2KHR *o) { VkSurfaceKHR h = f->surface; MINE return s && s->fake ? VK_ERROR_SURFACE_LOST_KHR : in->GetPhysicalDeviceSurfaceFormats2KHR(pd, f, n, o); LIST(fm, n, o, o[i].surfaceFormat = fm[i]); }
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice pd, VkSurfaceKHR h, uint32_t *n, VkPresentModeKHR *o) { MINE return s && s->fake ? VK_ERROR_SURFACE_LOST_KHR : in->GetPhysicalDeviceSurfacePresentModesKHR(pd, h, n, o); LIST(pm, n, o, o[i] = pm[i]); }
static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDevicePresentRectanglesKHR(VkPhysicalDevice pd, VkSurfaceKHR h, uint32_t *n, VkRect2D *o) {
    MINE return s && s->fake ? VK_ERROR_SURFACE_LOST_KHR : in->GetPhysicalDevicePresentRectanglesKHR(pd, h, n, o); if (!o) { *n = 1; return VK_SUCCESS; } if (!*n) return VK_INCOMPLETE; *n = 1; VkSurfaceCapabilitiesKHR c; VkResult r = caps(s, &c); *o = (VkRect2D){ { 0, 0 }, c.currentExtent }; return r;
}
static VKAPI_ATTR VkBool32 VKAPI_CALL GetPhysicalDeviceWaylandPresentationSupportKHR(VkPhysicalDevice pd, uint32_t f, struct wl_display *d) { struct inst *in = in_of(pd); return ours(in, pd) || in->GetPhysicalDeviceWaylandPresentationSupportKHR(pd, f, d); }
static VKAPI_ATTR VkBool32 VKAPI_CALL GetPhysicalDeviceXcbPresentationSupportKHR(VkPhysicalDevice pd, uint32_t f, xcb_connection_t *c, xcb_visualid_t v) { struct inst *in = in_of(pd); return ours(in, pd) || in->GetPhysicalDeviceXcbPresentationSupportKHR(pd, f, c, v); }
static VKAPI_ATTR VkBool32 VKAPI_CALL GetPhysicalDeviceXlibPresentationSupportKHR(VkPhysicalDevice pd, uint32_t f, Display *d, VisualID v) { struct inst *in = in_of(pd); return ours(in, pd) || in->GetPhysicalDeviceXlibPresentationSupportKHR(pd, f, d, v); }
// Extras for windows that only the real thing could do
static const char *const no[] = { "VK_KHR_present_id", "VK_KHR_present_wait", "VK_KHR_present_id2", "VK_KHR_present_wait2", "VK_EXT_swapchain_maintenance1", "VK_KHR_swapchain_maintenance1", "VK_KHR_shared_presentable_image", "VK_KHR_display_swapchain", "VK_KHR_swapchain_mutable_format", "VK_GOOGLE_display_timing",
    "VK_EXT_full_screen_exclusive", "VK_EXT_hdr_metadata", "VK_EXT_display_control", "VK_NV_present_barrier", "VK_NV_low_latency", "VK_NV_low_latency2", "VK_NV_acquire_winrt_display", "VK_KHR_incremental_present" };
static int never(const char *n) { for (size_t i = 0; i < sizeof no / sizeof *no; i++) if (!strcmp(no[i], n)) return 1; return 0; }
static VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer, uint32_t *n, VkExtensionProperties *o) {
    if (layer && !strcmp(layer, "VK_LAYER_THUNDER_present")) { *n = 0; return VK_SUCCESS; } struct inst *in = in_of(pd); if (layer || !ours(in, pd)) return in->EnumerateDeviceExtensionProperties(pd, layer, n, o);
    uint32_t k = 0, m = 0; VkResult r = in->EnumerateDeviceExtensionProperties(pd, 0, &k, 0); if (r) return r; VkExtensionProperties *e = calloc(k + 1, sizeof *e); if (!e) return VK_ERROR_OUT_OF_HOST_MEMORY;
    r = in->EnumerateDeviceExtensionProperties(pd, 0, &k, e); if (r) { free(e); return r; } for (uint32_t i = 0; i < k; i++) if (!never(e[i].extensionName)) e[m++] = e[i];
    if (!o) *n = m; else { if (*n < m) r = VK_INCOMPLETE; else *n = m; memcpy(o, e, *n * sizeof *e); } free(e); return r;
}
static void less(struct inst *in, VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) {
    if (!ours(in, pd)) return; for (VkBaseOutStructure *p = f->pNext; p; p = p->pNext) if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR || p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR || p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT) *(VkBool32 *)(p + 1) = VK_FALSE;
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) { struct inst *in = in_of(pd); in->GetPhysicalDeviceFeatures2(pd, f); less(in, pd, f); }
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2KHR(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) { struct inst *in = in_of(pd); in->GetPhysicalDeviceFeatures2KHR(pd, f); less(in, pd, f); }

// ---- device
static struct line *line_new(struct dev *d, VkQueue q, uint32_t fam) { struct line *l = q ? line_of(d, q) : 0; if (l || !q || !(l = calloc(1, sizeof *l))) return l; l->q = q; l->fam = fam; pthread_mutex_init(&l->m, 0); ADD(d->lines, l); return l; }
static VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *a, VkDevice *o) {
    struct inst *in = in_of(pd); VkLayerDeviceCreateInfo *l = (void *)ci->pNext, *cb = l; while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO)) l = (void *)l->pNext;
    while (cb && !(cb->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && cb->function == VK_LOADER_DATA_CALLBACK)) cb = (void *)cb->pNext; if (!l) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gi = l->u.pLayerInfo->pfnNextGetInstanceProcAddr; PFN_vkGetDeviceProcAddr get = l->u.pLayerInfo->pfnNextGetDeviceProcAddr; l->u.pLayerInfo = l->u.pLayerInfo->pNext;
    VkResult r = ((PFN_vkCreateDevice)gi(in->i, "vkCreateDevice"))(pd, ci, a, o); if (r) return r; struct dev *d = calloc(1, sizeof *d); if (!d) return VK_ERROR_OUT_OF_HOST_MEMORY;
    d->key = KEY(*o); d->d = *o; d->pd = pd; d->in = in; d->get = get; d->mark = cb ? cb->u.pfnSetDeviceLoaderData : 0; int sw = 0; for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) sw |= !strcmp(ci->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME); d->ours = sw && ours(in, pd);
#define X(n) d->n = (PFN_vk##n)get(*o, "vk" #n);
    D(X)
#undef X
    in->GetPhysicalDeviceMemoryProperties(pd, &d->mp); ADD(devs, d);
    if (d->ours) for (uint32_t i = 0; i < ci->queueCreateInfoCount && !d->first; i++) { const VkDeviceQueueCreateInfo *q = &ci->pQueueCreateInfos[i]; VkQueue h = 0; if (q->flags) continue; d->GetDeviceQueue(*o, q->queueFamilyIndex, 0, &h); if (h && d->mark) d->mark(*o, h); d->first = line_new(d, h, q->queueFamilyIndex); }
    return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice h, const VkAllocationCallbacks *a) { if (!h) return; struct dev *d = dev_of(h); d->DestroyDevice(h, a); CUT(struct dev, devs, d); for (struct line *l = d->lines, *n; l; l = n) { n = l->next; free(l); } free(d); }
static VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice h, uint32_t f, uint32_t i, VkQueue *o) { struct dev *d = dev_of(h); d->GetDeviceQueue(h, f, i, o); line_new(d, *o, f); }
static VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice h, const VkDeviceQueueInfo2 *i, VkQueue *o) { struct dev *d = dev_of(h); d->GetDeviceQueue2(h, i, o); line_new(d, *o, i->queueFamilyIndex); }
// Asking for the next picture may use a queue the game is using on another thread. So everybody takes turns
#define TURN(q, call) struct dev *d = dev_of(q); struct line *l = line_of(d, q); if (l) pthread_mutex_lock(&l->m); VkResult r = call; if (l) pthread_mutex_unlock(&l->m); return r
static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f) { TURN(q, d->QueueSubmit(q, n, s, f)); }
static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f) { TURN(q, d->QueueSubmit2(q, n, s, f)); }
static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2KHR(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f) { TURN(q, d->QueueSubmit2KHR(q, n, s, f)); }
static VKAPI_ATTR VkResult VKAPI_CALL QueueBindSparse(VkQueue q, uint32_t n, const VkBindSparseInfo *s, VkFence f) { TURN(q, d->QueueBindSparse(q, n, s, f)); }
static VKAPI_ATTR VkResult VKAPI_CALL QueueWaitIdle(VkQueue q) {      // waits without holding anybody else up
    struct dev *d = dev_of(q); struct line *l = line_of(d, q); VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, 0 }; VkFence f; if (!l || d->CreateFence(d->d, &fi, 0, &f)) return d->QueueWaitIdle(q);
    pthread_mutex_lock(&l->m); VkResult r = d->QueueSubmit(q, 0, 0, f); pthread_mutex_unlock(&l->m); if (!r) r = d->WaitForFences(d->d, 1, &f, VK_TRUE, UINT64_MAX); d->DestroyFence(d->d, f, 0); return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL DeviceWaitIdle(VkDevice h) { struct dev *d = dev_of(h); if (d->first) pthread_mutex_lock(&d->first->m); VkResult r = d->DeviceWaitIdle(h); if (d->first) pthread_mutex_unlock(&d->first->m); return r; }

// ---- the pictures. FREE, then the game has it, then it's on its way to the window
enum { FREE, GAME, WAY };
struct pic { VkImage i; VkDeviceMemory m, bm; VkBuffer b; void *p; VkCommandBuffer c; VkFence f; int st; uint64_t age; };
struct chain { struct dev *d; struct surf *s; uint32_t w, h, n; VkPresentModeKHR mode; int swap, flush; struct pic im[MOST]; VkCommandPool pool; uint32_t fam; struct window *win; pthread_t t; pthread_mutex_t m; pthread_cond_t c; int todo[MOST], nt, end, old; _Atomic int state; uint64_t age; };
static uint32_t memtype(struct dev *d, uint32_t bits, VkMemoryPropertyFlags want) { for (uint32_t i = 0; i < d->mp.memoryTypeCount; i++) if (bits >> i & 1 && (d->mp.memoryTypes[i].propertyFlags & want) == want) return i; return ~0u; }
static void *carry(void *a) {
    struct chain *c = a; struct dev *d = c->d; pthread_mutex_lock(&c->m);
    for (;;) {
        while (!c->nt && !c->end) pthread_cond_wait(&c->c, &c->m); if (!c->nt) break; int i = c->todo[0]; memmove(c->todo, c->todo + 1, (size_t)--c->nt * sizeof(int)); int skip = 0; pthread_mutex_unlock(&c->m);
        struct pic *p = &c->im[i]; VkResult r = d->WaitForFences(d->d, 1, &p->f, VK_TRUE, UINT64_MAX); d->ResetFences(d->d, 1, &p->f); if (r) c->state = r;
        if (c->mode == VK_PRESENT_MODE_MAILBOX_KHR) { pthread_mutex_lock(&c->m); skip = c->nt > 0; pthread_mutex_unlock(&c->m); }      // a newer one is already behind it
        if (!r && !skip) { if (c->flush) { VkMappedMemoryRange g = { VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, 0, p->bm, 0, VK_WHOLE_SIZE }; d->InvalidateMappedMemoryRanges(d->d, 1, &g); } int k = window_show(c->win, p->p, c->mode == VK_PRESENT_MODE_FIFO_KHR || c->mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR); if (k) c->state = k < 0 ? VK_ERROR_SURFACE_LOST_KHR : VK_SUBOPTIMAL_KHR; }
        pthread_mutex_lock(&c->m); p->st = FREE; p->age = ++c->age; pthread_cond_broadcast(&c->c);
    }
    pthread_mutex_unlock(&c->m); return 0;
}
static void gone(struct chain *c) {
    struct dev *d = c->d; if (c->t) { pthread_mutex_lock(&c->m); c->end = 1; pthread_cond_broadcast(&c->c); pthread_mutex_unlock(&c->m); pthread_join(c->t, 0); } window_drop(c->win);
    for (uint32_t i = 0; i < c->n; i++) { struct pic *p = &c->im[i]; d->DestroyFence(d->d, p->f, 0); d->DestroyBuffer(d->d, p->b, 0); d->DestroyImage(d->d, p->i, 0); d->FreeMemory(d->d, p->bm, 0); d->FreeMemory(d->d, p->m, 0); }
    d->DestroyCommandPool(d->d, c->pool, 0); pthread_mutex_destroy(&c->m); pthread_cond_destroy(&c->c); free(c);
}
#define CH(h) ((struct chain *)(uintptr_t)(h))
static VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice h, const VkSwapchainCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSwapchainKHR *o) {
    (void)a; struct dev *d = dev_of(h); struct surf *s = surf_of(ci->surface); if (!s) return VK_ERROR_SURFACE_LOST_KHR; struct chain *c = calloc(1, sizeof *c); if (!c) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (ci->oldSwapchain) { struct chain *w = CH(ci->oldSwapchain); pthread_mutex_lock(&w->m); w->old = 1; while (w->nt) pthread_cond_wait(&w->c, &w->m); pthread_cond_broadcast(&w->c); pthread_mutex_unlock(&w->m); }
    c->d = d; c->s = s; c->w = ci->imageExtent.width; c->h = ci->imageExtent.height; c->mode = ci->presentMode; c->fam = ~0u; pthread_mutex_init(&c->m, 0); pthread_condattr_t ca; pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC); pthread_cond_init(&c->c, &ca);
    uint32_t want = ci->minImageCount < 3 && c->mode != VK_PRESENT_MODE_IMMEDIATE_KHR ? 3 : ci->minImageCount; if (want > MOST) want = MOST; VkResult r = VK_SUCCESS; int kind = ci->imageFormat == VK_FORMAT_B8G8R8A8_UNORM || ci->imageFormat == VK_FORMAT_B8G8R8A8_SRGB ? 0 : ci->imageFormat == VK_FORMAT_R8G8B8A8_UNORM || ci->imageFormat == VK_FORMAT_R8G8B8A8_SRGB ? 1 : ci->imageFormat == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? 2 : ci->imageFormat == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 3 : -1; if (kind < 0) r = VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < want && !r; i++) {
        struct pic *p = &c->im[i]; c->n = i + 1; VkMemoryRequirements q;
        VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, ci->imageFormat, { c->w, c->h, 1 }, 1, ci->imageArrayLayers, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, ci->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, ci->imageSharingMode, ci->queueFamilyIndexCount, ci->pQueueFamilyIndices, VK_IMAGE_LAYOUT_UNDEFINED };
        if ((r = d->CreateImage(h, &ii, 0, &p->i))) break; d->GetImageMemoryRequirements(h, p->i, &q); uint32_t t = memtype(d, q.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (t == ~0u) t = memtype(d, q.memoryTypeBits, 0);
        VkMemoryAllocateInfo mi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, q.size, t }; if ((r = d->AllocateMemory(h, &mi, 0, &p->m)) || (r = d->BindImageMemory(h, p->i, p->m, 0))) break;
        VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, (VkDeviceSize)c->w * c->h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, 0, 0 }; if ((r = d->CreateBuffer(h, &bi, 0, &p->b))) break; d->GetBufferMemoryRequirements(h, p->b, &q);
        t = memtype(d, q.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT); if (t == ~0u) t = memtype(d, q.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT); if (t == ~0u) { r = VK_ERROR_OUT_OF_DEVICE_MEMORY; break; } c->flush = !(d->mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        mi.allocationSize = q.size; mi.memoryTypeIndex = t; if ((r = d->AllocateMemory(h, &mi, 0, &p->bm)) || (r = d->BindBufferMemory(h, p->b, p->bm, 0)) || (r = d->MapMemory(h, p->bm, 0, VK_WHOLE_SIZE, 0, &p->p))) break;
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, 0 }; r = d->CreateFence(h, &fi, 0, &p->f);
    }
    if (!r && !(c->win = window_new(&s->at, c->w, c->h, kind, ci->compositeAlpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR))) r = VK_ERROR_SURFACE_LOST_KHR; if (!r && pthread_create(&c->t, 0, carry, c)) { c->t = 0; r = VK_ERROR_OUT_OF_HOST_MEMORY; }
    if (r) { gone(c); return r; } *o = (VkSwapchainKHR)(uintptr_t)c; return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice h, VkSwapchainKHR s, const VkAllocationCallbacks *a) { (void)h; (void)a; if (s) gone(CH(s)); }
static VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice h, VkSwapchainKHR s, uint32_t *n, VkImage *o) { (void)h; struct chain *c = CH(s); if (!o) { *n = c->n; return VK_SUCCESS; } uint32_t k = *n < c->n ? *n : c->n; for (uint32_t i = 0; i < k; i++) o[i] = c->im[i].i; *n = k; return k < c->n ? VK_INCOMPLETE : VK_SUCCESS; }
static VkResult acquire(struct chain *c, uint64_t ns, VkSemaphore sem, VkFence f, uint32_t *o) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); int ever = ns > 1000000000ull * 86400; if (!ever) { ns += (uint64_t)t.tv_nsec; t.tv_sec += (time_t)(ns / 1000000000); t.tv_nsec = (long)(ns % 1000000000); } int best;
    pthread_mutex_lock(&c->m); for (;;) {
        best = -1; if (c->old) { pthread_mutex_unlock(&c->m); return VK_ERROR_OUT_OF_DATE_KHR; } if (c->state < 0) { VkResult r = c->state; pthread_mutex_unlock(&c->m); return r; }
        for (uint32_t i = 0; i < c->n; i++) if (c->im[i].st == FREE && (best < 0 || c->im[i].age < c->im[best].age)) best = (int)i; if (best >= 0) break;
        if (ever ? pthread_cond_wait(&c->c, &c->m) : pthread_cond_timedwait(&c->c, &c->m, &t)) { pthread_mutex_unlock(&c->m); return ns ? VK_TIMEOUT : VK_NOT_READY; }
    }
    c->im[best].st = GAME; pthread_mutex_unlock(&c->m); *o = (uint32_t)best; if (!sem && !f) return c->state;
    struct line *l = c->d->first; VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 0, 0, sem ? 1 : 0, &sem }; pthread_mutex_lock(&l->m); VkResult r = c->d->QueueSubmit(l->q, 1, &si, f); pthread_mutex_unlock(&l->m); return r ? r : c->state;
}
static VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImageKHR(VkDevice h, VkSwapchainKHR s, uint64_t ns, VkSemaphore sem, VkFence f, uint32_t *o) { (void)h; return acquire(CH(s), ns, sem, f, o); }
static VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImage2KHR(VkDevice h, const VkAcquireNextImageInfoKHR *i, uint32_t *o) { (void)h; return acquire(CH(i->swapchain), i->timeout, i->semaphore, i->fence, o); }
static VkResult record(struct chain *c, uint32_t fam) {      // the same few commands every time, so they're written down once
    struct dev *d = c->d; if (c->fam == fam) return VK_SUCCESS; if (c->pool) { d->DeviceWaitIdle(d->d); d->DestroyCommandPool(d->d, c->pool, 0); c->pool = 0; } VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, 0, fam }; VkResult r = d->CreateCommandPool(d->d, &pi, 0, &c->pool); if (r) return r;
    for (uint32_t i = 0; i < c->n; i++) {
        struct pic *p = &c->im[i]; VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, c->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; if ((r = d->AllocateCommandBuffers(d->d, &ai, &p->c))) return r; if (d->mark) d->mark(d->d, p->c);
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, 0, 0 }; VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p->i, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkBufferImageCopy g = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { c->w, c->h, 1 } }; VkBufferMemoryBarrier e = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p->b, 0, VK_WHOLE_SIZE };
        d->BeginCommandBuffer(p->c, &bi); d->CmdPipelineBarrier(p->c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b); d->CmdCopyImageToBuffer(p->c, p->i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, p->b, 1, &g);
        b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; d->CmdPipelineBarrier(p->c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, 0, 1, &e, 1, &b); if ((r = d->EndCommandBuffer(p->c))) return r;
    }
    c->fam = fam; return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue q, const VkPresentInfoKHR *pi) {
    struct dev *d = dev_of(q); struct line *l = line_of(d, q); VkResult all_ = VK_SUCCESS; VkPipelineStageFlags st[32]; for (int i = 0; i < 32; i++) st[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; if (!l) return VK_ERROR_DEVICE_LOST;
    for (uint32_t k = 0; k < pi->swapchainCount; k++) {
        struct chain *c = CH(pi->pSwapchains[k]); uint32_t i = pi->pImageIndices[k]; struct pic *p = &c->im[i]; VkResult r = record(c, l->fam); uint32_t nw = k ? 0 : pi->waitSemaphoreCount > 32 ? 32 : pi->waitSemaphoreCount;
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, nw, pi->pWaitSemaphores, st, 1, &p->c, 0, 0 }; if (!r) { pthread_mutex_lock(&l->m); r = d->QueueSubmit(q, 1, &si, p->f); pthread_mutex_unlock(&l->m); }
        pthread_mutex_lock(&c->m); if (r) p->st = FREE; else { p->st = WAY; c->todo[c->nt++] = (int)i; } pthread_cond_broadcast(&c->c); pthread_mutex_unlock(&c->m); if (!r) r = c->state; if (pi->pResults) pi->pResults[k] = r; if (r && all_ >= 0) all_ = r;
    }
    return all_;
}
static VKAPI_ATTR VkResult VKAPI_CALL GetDeviceGroupPresentCapabilitiesKHR(VkDevice h, VkDeviceGroupPresentCapabilitiesKHR *c) { (void)h; memset(c->presentMask, 0, sizeof c->presentMask); c->presentMask[0] = 1; c->modes = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL GetDeviceGroupSurfacePresentModesKHR(VkDevice h, VkSurfaceKHR s, VkDeviceGroupPresentModeFlagsKHR *m) { (void)h; (void)s; *m = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR; return VK_SUCCESS; }

// ---- the way in
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice h, const char *n);
#define G(f) if (!strcmp(n, "vk" #f)) return (PFN_vkVoidFunction)f;
#define SAME(f) if (!strcmp(n, "vk" #f)) return in->f ? (PFN_vkVoidFunction)f : 0;
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice h, const char *n) {
    G(GetDeviceProcAddr) G(DestroyDevice) struct dev *d = dev_of(h), *in = d; if (!d) return 0; if (!d->ours) return d->get(h, n);
    SAME(GetDeviceQueue) SAME(GetDeviceQueue2) SAME(QueueSubmit) SAME(QueueSubmit2) SAME(QueueSubmit2KHR) SAME(QueueBindSparse) SAME(QueueWaitIdle) SAME(DeviceWaitIdle) SAME(CreateSwapchainKHR) SAME(DestroySwapchainKHR) SAME(GetSwapchainImagesKHR) SAME(AcquireNextImageKHR) SAME(AcquireNextImage2KHR) SAME(QueuePresentKHR)
    SAME(GetDeviceGroupPresentCapabilitiesKHR) SAME(GetDeviceGroupSurfacePresentModesKHR) return d->get(h, n);
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance i, const char *n) {
    G(GetInstanceProcAddr) G(CreateInstance) if (!i) return 0; G(GetDeviceProcAddr) G(DestroyInstance) G(CreateDevice) G(EnumerateDeviceExtensionProperties) struct inst *in = in_of(i); if (!in) return 0;
#ifdef TRYOUT
    G(GetPhysicalDeviceProperties) G(GetPhysicalDeviceProperties2)
#endif
    SAME(GetPhysicalDeviceFeatures2) SAME(GetPhysicalDeviceFeatures2KHR) SAME(CreateWaylandSurfaceKHR) SAME(CreateXcbSurfaceKHR) SAME(CreateXlibSurfaceKHR) SAME(DestroySurfaceKHR) SAME(GetPhysicalDeviceSurfaceSupportKHR) SAME(GetPhysicalDeviceSurfaceCapabilitiesKHR) SAME(GetPhysicalDeviceSurfaceFormatsKHR) SAME(GetPhysicalDeviceSurfacePresentModesKHR)
    SAME(GetPhysicalDeviceSurfaceCapabilities2KHR) SAME(GetPhysicalDeviceSurfaceFormats2KHR) SAME(GetPhysicalDevicePresentRectanglesKHR) SAME(GetPhysicalDeviceWaylandPresentationSupportKHR) SAME(GetPhysicalDeviceXcbPresentationSupportKHR) SAME(GetPhysicalDeviceXlibPresentationSupportKHR) return in->get(i, n);
}
EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v) { if (v->loaderLayerInterfaceVersion < 2) return VK_ERROR_INITIALIZATION_FAILED; v->loaderLayerInterfaceVersion = 2; v->pfnGetInstanceProcAddr = GetInstanceProcAddr; v->pfnGetDeviceProcAddr = GetDeviceProcAddr; v->pfnGetPhysicalDeviceProcAddr = 0; return VK_SUCCESS; }
