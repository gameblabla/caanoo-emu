#include "gles1vk_internal.h"

#include <dlfcn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void pipeline_cache_destroy_all(G1VK_Context *ctx, G1VK_VkWindowSurface *surface);

static PFN_vkGetInstanceProcAddr load_gipa(void *lib) {
    union {
        void *object;
        PFN_vkGetInstanceProcAddr func;
    } cast;
    cast.object = dlsym(lib, "vkGetInstanceProcAddr");
    return cast.func;
}

static PFN_vkVoidFunction load_instance(G1VK_VkDispatch *vk, const char *name) {
    return vk->GetInstanceProcAddr(vk->instance, name);
}

static PFN_vkVoidFunction load_device(G1VK_VkDispatch *vk, const char *name) {
    return vk->GetDeviceProcAddr(vk->device, name);
}

static void log_vk_failure(const char *where, VkResult result) {
    const char *env = getenv("G1VK_LOG_VULKAN");
    if (env && env[0] && strcmp(env, "0") != 0) {
        fprintf(stderr, "gles1vk: %s failed with VkResult %d\n", where, (int)result);
    }
}

static bool extension_name_present(const VkExtensionProperties *props, uint32_t count, const char *name) {
    if (!props || !name) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (strcmp(props[i].extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

static void log_vk_note(const char *msg) {
    const char *env = getenv("G1VK_LOG_VULKAN");
    if (env && env[0] && strcmp(env, "0") != 0) {
        fprintf(stderr, "gles1vk: %s\n", msg);
    }
}

static const G1VK_VulkanSurfaceProvider *surface_provider_from_native(const G1VK_NativeWindow *native) {
    if (!native || native->platform != G1VK_NATIVE_PLATFORM_VULKAN_SURFACE_PROVIDER) {
        return NULL;
    }
    const G1VK_VulkanSurfaceProvider *provider = (const G1VK_VulkanSurfaceProvider *)native->display;
    if (!provider ||
        provider->magic != G1VK_VULKAN_SURFACE_PROVIDER_MAGIC ||
        provider->struct_size < sizeof(*provider) ||
        !provider->get_instance_extensions ||
        !provider->create_surface) {
        return NULL;
    }
    return provider;
}

static bool add_instance_extension(const VkExtensionProperties *available, uint32_t available_count,
                                   const char **enabled, uint32_t *enabled_count, uint32_t enabled_cap,
                                   const char *name, bool required) {
    if (!name || !enabled || !enabled_count) {
        return false;
    }
    for (uint32_t i = 0u; i < *enabled_count; ++i) {
        if (strcmp(enabled[i], name) == 0) {
            return true;
        }
    }
    if (!extension_name_present(available, available_count, name)) {
        if (required) {
            log_vk_note("required Vulkan instance extension unavailable");
        }
        return !required;
    }
    if (*enabled_count >= enabled_cap) {
        log_vk_note("too many Vulkan instance extensions requested");
        return false;
    }
    enabled[(*enabled_count)++] = name;
    return true;
}

static bool present_wait_idle_enabled(void) {
    const char *v = getenv("G1VK_PRESENT_WAIT_IDLE");
    return v && *v && strcmp(v, "0") != 0;
}

static bool find_memory_type(G1VK_VkDispatch *vk, uint32_t type_bits, VkFlags required, uint32_t *out_index) {
    for (uint32_t i = 0; i < vk->memory_properties.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) && ((vk->memory_properties.memoryTypes[i].propertyFlags & required) == required)) {
            *out_index = i;
            return true;
        }
    }
    return false;
}

static bool find_memory_type_preferred(G1VK_VkDispatch *vk, uint32_t type_bits, VkFlags preferred, uint32_t *out_index) {
    if (find_memory_type(vk, type_bits, preferred, out_index)) {
        return true;
    }
    for (uint32_t i = 0; i < vk->memory_properties.memoryTypeCount; ++i) {
        if (type_bits & (1u << i)) {
            *out_index = i;
            return true;
        }
    }
    return false;
}

static bool find_host_upload_memory_type(G1VK_VkDispatch *vk, uint32_t type_bits, bool can_flush, uint32_t *out_index) {
    const char *force_coherent = getenv("G1VK_FORCE_COHERENT_UPLOAD_MEMORY");
    bool prefer_cached = !(force_coherent && *force_coherent && strcmp(force_coherent, "0") != 0);
    if (prefer_cached && can_flush && find_memory_type(vk, type_bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, out_index)) {
        return true;
    }
    if (find_memory_type(vk, type_bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, out_index)) {
        return true;
    }
    return can_flush && find_memory_type(vk, type_bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, out_index);
}

static VkDeviceSize grow_upload_buffer_size(size_t requested) {
    VkDeviceSize size = (VkDeviceSize)requested;
    VkDeviceSize cap = 4096u;
    while (cap < size && cap < ((VkDeviceSize)1u << 31)) {
        cap <<= 1u;
    }
    return cap >= size ? cap : size;
}

static bool create_vk_surface_from_native(G1VK_VkDispatch *vk, const G1VK_NativeWindow *native,
                                          VkSurfaceKHR *out_surface, const char *log_where) {
    if (!vk || !native || !out_surface || !vk->instance) {
        return false;
    }
    *out_surface = VK_NULL_HANDLE;
    VkResult r = VK_ERROR_EXTENSION_NOT_PRESENT;
    const G1VK_VulkanSurfaceProvider *provider = surface_provider_from_native(native);
    if (provider) {
        uint64_t surface_handle = 0u;
        if (!provider->create_surface(provider->userdata, (void *)vk->instance, &surface_handle) || surface_handle == 0u) {
            log_vk_note("Vulkan surface provider failed to create a surface");
            return false;
        }
        *out_surface = (VkSurfaceKHR)surface_handle;
        return true;
    }
    if (native->platform == G1VK_NATIVE_PLATFORM_XLIB) {
        if (!vk->has_khr_xlib_surface || !vk->CreateXlibSurfaceKHR) {
            return false;
        }
        VkXlibSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        ci.dpy = native->display;
        ci.window = native->window;
        r = vk->CreateXlibSurfaceKHR(vk->instance, &ci, NULL, out_surface);
    } else if (native->platform == G1VK_NATIVE_PLATFORM_XCB) {
        if (!vk->has_khr_xcb_surface || !vk->CreateXcbSurfaceKHR) {
            return false;
        }
        VkXcbSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
        ci.connection = native->display;
        ci.window = (uint32_t)native->window;
        r = vk->CreateXcbSurfaceKHR(vk->instance, &ci, NULL, out_surface);
    } else if (native->platform == G1VK_NATIVE_PLATFORM_WAYLAND) {
        if (!vk->has_khr_wayland_surface || !vk->CreateWaylandSurfaceKHR) {
            return false;
        }
        VkWaylandSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        ci.display = native->display;
        ci.surface = native->surface;
        r = vk->CreateWaylandSurfaceKHR(vk->instance, &ci, NULL, out_surface);
    } else if (native->platform == G1VK_NATIVE_PLATFORM_ANDROID) {
        if (!vk->has_khr_android_surface || !vk->CreateAndroidSurfaceKHR) {
            return false;
        }
        VkAndroidSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        ci.window = native->surface;
        r = vk->CreateAndroidSurfaceKHR(vk->instance, &ci, NULL, out_surface);
    } else {
        return false;
    }
    if (r != VK_SUCCESS || *out_surface == VK_NULL_HANDLE) {
        log_vk_failure(log_where ? log_where : "vkCreate*SurfaceKHR", r);
        *out_surface = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static VkQueue present_queue_for_submit(const G1VK_VkDispatch *vk) {
    return (vk && vk->present_queue) ? vk->present_queue : (vk ? vk->queue : VK_NULL_HANDLE);
}

static bool g1vk_vk_init_common(G1VK_Context *ctx, const G1VK_NativeWindow *native) {
    if (!ctx) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (vk->ready) {
        return true;
    }
    if (vk->attempted) {
        return false;
    }
    vk->attempted = true;

    vk->libvulkan = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!vk->libvulkan) {
        vk->libvulkan = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!vk->libvulkan) {
        return false;
    }

    vk->GetInstanceProcAddr = load_gipa(vk->libvulkan);
    if (!vk->GetInstanceProcAddr) {
        return false;
    }
    vk->CreateInstance = (PFN_vkCreateInstance)vk->GetInstanceProcAddr(NULL, "vkCreateInstance");
    vk->EnumerateInstanceExtensionProperties = (PFN_vkEnumerateInstanceExtensionProperties)vk->GetInstanceProcAddr(NULL, "vkEnumerateInstanceExtensionProperties");
    if (!vk->CreateInstance || !vk->EnumerateInstanceExtensionProperties) {
        return false;
    }

    uint32_t inst_ext_count = 0u;
    VkResult er = vk->EnumerateInstanceExtensionProperties(NULL, &inst_ext_count, NULL);
    VkExtensionProperties *inst_exts_available = NULL;
    if (er == VK_SUCCESS && inst_ext_count > 0u) {
        inst_exts_available = (VkExtensionProperties *)calloc(inst_ext_count, sizeof(*inst_exts_available));
        if (inst_exts_available) {
            er = vk->EnumerateInstanceExtensionProperties(NULL, &inst_ext_count, inst_exts_available);
            if (er != VK_SUCCESS) {
                free(inst_exts_available);
                inst_exts_available = NULL;
                inst_ext_count = 0u;
            }
        }
    }
    vk->has_khr_surface = extension_name_present(inst_exts_available, inst_ext_count, VK_KHR_SURFACE_EXTENSION_NAME);
    vk->has_khr_xlib_surface = extension_name_present(inst_exts_available, inst_ext_count, VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
    vk->has_khr_xcb_surface = extension_name_present(inst_exts_available, inst_ext_count, VK_KHR_XCB_SURFACE_EXTENSION_NAME);
    vk->has_khr_wayland_surface = extension_name_present(inst_exts_available, inst_ext_count, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
    vk->has_khr_android_surface = extension_name_present(inst_exts_available, inst_ext_count, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
    vk->has_khr_display = extension_name_present(inst_exts_available, inst_ext_count, VK_KHR_DISPLAY_EXTENSION_NAME);

    const char *enabled_instance_extensions[16];
    uint32_t enabled_instance_extension_count = 0u;
    if (vk->has_khr_surface) {
        add_instance_extension(inst_exts_available, inst_ext_count, enabled_instance_extensions, &enabled_instance_extension_count, 16u, VK_KHR_SURFACE_EXTENSION_NAME, false);
        if (vk->has_khr_xlib_surface) {
            add_instance_extension(inst_exts_available, inst_ext_count, enabled_instance_extensions, &enabled_instance_extension_count, 16u, VK_KHR_XLIB_SURFACE_EXTENSION_NAME, false);
        }
        if (vk->has_khr_xcb_surface) {
            add_instance_extension(inst_exts_available, inst_ext_count, enabled_instance_extensions, &enabled_instance_extension_count, 16u, VK_KHR_XCB_SURFACE_EXTENSION_NAME, false);
        }
        if (vk->has_khr_wayland_surface) {
            add_instance_extension(inst_exts_available, inst_ext_count, enabled_instance_extensions, &enabled_instance_extension_count, 16u, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME, false);
        }
        if (vk->has_khr_android_surface) {
            add_instance_extension(inst_exts_available, inst_ext_count, enabled_instance_extensions, &enabled_instance_extension_count, 16u, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME, false);
        }
        if (vk->has_khr_display) {
            add_instance_extension(inst_exts_available, inst_ext_count, enabled_instance_extensions, &enabled_instance_extension_count, 16u, VK_KHR_DISPLAY_EXTENSION_NAME, false);
        }
    } else {
        log_vk_note("VK_KHR_surface unavailable; Vulkan WSI window surfaces disabled");
    }

    const G1VK_VulkanSurfaceProvider *provider = surface_provider_from_native(native);
    if (provider) {
        uint32_t provider_ext_count = 0u;
        if (!provider->get_instance_extensions(provider->userdata, &provider_ext_count, NULL)) {
            free(inst_exts_available);
            log_vk_note("Vulkan surface provider could not report required instance extensions");
            return false;
        }
        if (provider_ext_count > 16u) {
            free(inst_exts_available);
            log_vk_note("Vulkan surface provider requested too many instance extensions");
            return false;
        }
        const char *provider_exts[16];
        memset(provider_exts, 0, sizeof(provider_exts));
        if (provider_ext_count > 0u) {
            uint32_t writable_count = provider_ext_count;
            if (!provider->get_instance_extensions(provider->userdata, &writable_count, provider_exts) ||
                writable_count > provider_ext_count) {
                free(inst_exts_available);
                log_vk_note("Vulkan surface provider failed while filling instance extensions");
                return false;
            }
            for (uint32_t i = 0u; i < writable_count; ++i) {
                if (!add_instance_extension(inst_exts_available, inst_ext_count,
                                            enabled_instance_extensions, &enabled_instance_extension_count, 16u,
                                            provider_exts[i], true)) {
                    free(inst_exts_available);
                    return false;
                }
            }
        }
    }

    VkApplicationInfo app;
    memset(&app, 0, sizeof(app));
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "gles1vk-app";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "gles1vk";
    app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo ici;
    memset(&ici, 0, sizeof(ici));
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = enabled_instance_extension_count;
    ici.ppEnabledExtensionNames = enabled_instance_extension_count ? enabled_instance_extensions : NULL;

    VkResult r = vk->CreateInstance(&ici, NULL, &vk->instance);
    free(inst_exts_available);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateInstance", r);
        return false;
    }

    vk->DestroyInstance = (PFN_vkDestroyInstance)load_instance(vk, "vkDestroyInstance");
    vk->EnumeratePhysicalDevices = (PFN_vkEnumeratePhysicalDevices)load_instance(vk, "vkEnumeratePhysicalDevices");
    vk->GetPhysicalDeviceQueueFamilyProperties = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)load_instance(vk, "vkGetPhysicalDeviceQueueFamilyProperties");
    vk->GetPhysicalDeviceMemoryProperties = (PFN_vkGetPhysicalDeviceMemoryProperties)load_instance(vk, "vkGetPhysicalDeviceMemoryProperties");
    vk->CreateDevice = (PFN_vkCreateDevice)load_instance(vk, "vkCreateDevice");
    vk->GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)load_instance(vk, "vkGetDeviceProcAddr");
    vk->EnumerateDeviceExtensionProperties = (PFN_vkEnumerateDeviceExtensionProperties)load_instance(vk, "vkEnumerateDeviceExtensionProperties");
    if (vk->has_khr_surface) {
        vk->DestroySurfaceKHR = (PFN_vkDestroySurfaceKHR)load_instance(vk, "vkDestroySurfaceKHR");
        vk->GetPhysicalDeviceSurfaceSupportKHR = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)load_instance(vk, "vkGetPhysicalDeviceSurfaceSupportKHR");
        vk->GetPhysicalDeviceSurfaceCapabilitiesKHR = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)load_instance(vk, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        vk->GetPhysicalDeviceSurfaceFormatsKHR = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)load_instance(vk, "vkGetPhysicalDeviceSurfaceFormatsKHR");
        vk->GetPhysicalDeviceSurfacePresentModesKHR = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)load_instance(vk, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    }
    if (vk->has_khr_xlib_surface) {
        vk->CreateXlibSurfaceKHR = (PFN_vkCreateXlibSurfaceKHR)load_instance(vk, "vkCreateXlibSurfaceKHR");
    }
    if (vk->has_khr_xcb_surface) {
        vk->CreateXcbSurfaceKHR = (PFN_vkCreateXcbSurfaceKHR)load_instance(vk, "vkCreateXcbSurfaceKHR");
    }
    if (vk->has_khr_wayland_surface) {
        vk->CreateWaylandSurfaceKHR = (PFN_vkCreateWaylandSurfaceKHR)load_instance(vk, "vkCreateWaylandSurfaceKHR");
    }
    if (vk->has_khr_android_surface) {
        vk->CreateAndroidSurfaceKHR = (PFN_vkCreateAndroidSurfaceKHR)load_instance(vk, "vkCreateAndroidSurfaceKHR");
    }

    if (!vk->DestroyInstance || !vk->EnumeratePhysicalDevices || !vk->GetPhysicalDeviceQueueFamilyProperties ||
        !vk->GetPhysicalDeviceMemoryProperties || !vk->CreateDevice || !vk->GetDeviceProcAddr ||
        !vk->EnumerateDeviceExtensionProperties) {
        g1vk_vk_shutdown(ctx);
        return false;
    }

    uint32_t physical_count = 0;
    r = vk->EnumeratePhysicalDevices(vk->instance, &physical_count, NULL);
    if (r != VK_SUCCESS || physical_count == 0) {
        log_vk_failure("vkEnumeratePhysicalDevices(count)", r);
        g1vk_vk_shutdown(ctx);
        return false;
    }
    VkPhysicalDevice *physical = (VkPhysicalDevice *)calloc(physical_count, sizeof(*physical));
    if (!physical) {
        g1vk_vk_shutdown(ctx);
        return false;
    }
    r = vk->EnumeratePhysicalDevices(vk->instance, &physical_count, physical);
    if (r != VK_SUCCESS || physical_count == 0) {
        free(physical);
        log_vk_failure("vkEnumeratePhysicalDevices(list)", r);
        g1vk_vk_shutdown(ctx);
        return false;
    }

    VkSurfaceKHR probe_surface = VK_NULL_HANDLE;
    bool have_probe_surface = false;
    if (native && vk->has_khr_surface && vk->DestroySurfaceKHR && vk->GetPhysicalDeviceSurfaceSupportKHR) {
        have_probe_surface = create_vk_surface_from_native(vk, native, &probe_surface, "vkCreate*SurfaceKHR(probe)");
        if (have_probe_surface) {
            log_vk_note("using native Vulkan surface to select graphics/present queues");
        } else {
            log_vk_note("could not create native probe surface; falling back to graphics-only queue selection");
        }
    }

    bool found = false;
    for (uint32_t p = 0; p < physical_count && !found; ++p) {
        uint32_t q_count = 0;
        vk->GetPhysicalDeviceQueueFamilyProperties(physical[p], &q_count, NULL);
        if (q_count == 0) {
            continue;
        }
        VkQueueFamilyProperties *q_props = (VkQueueFamilyProperties *)calloc(q_count, sizeof(*q_props));
        if (!q_props) {
            continue;
        }
        vk->GetPhysicalDeviceQueueFamilyProperties(physical[p], &q_count, q_props);
        uint32_t graphics_family = UINT32_MAX;
        uint32_t present_family = UINT32_MAX;
        uint32_t combined_family = UINT32_MAX;
        for (uint32_t q = 0; q < q_count; ++q) {
            if (q_props[q].queueCount == 0) {
                continue;
            }
            const bool graphics = (q_props[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0u;
            bool present = !have_probe_surface;
            if (have_probe_surface) {
                VkBool32 supported = VK_FALSE;
                VkResult sr = vk->GetPhysicalDeviceSurfaceSupportKHR(physical[p], q, probe_surface, &supported);
                present = (sr == VK_SUCCESS && supported == VK_TRUE);
                if (sr != VK_SUCCESS) {
                    log_vk_failure("vkGetPhysicalDeviceSurfaceSupportKHR(probe)", sr);
                }
            }
            if (graphics && graphics_family == UINT32_MAX) {
                graphics_family = q;
            }
            if (present && present_family == UINT32_MAX) {
                present_family = q;
            }
            if (graphics && present) {
                combined_family = q;
                break;
            }
        }
        if (combined_family != UINT32_MAX) {
            vk->physical_device = physical[p];
            vk->queue_family = combined_family;
            vk->present_queue_family = combined_family;
            found = true;
        } else if (graphics_family != UINT32_MAX && present_family != UINT32_MAX) {
            vk->physical_device = physical[p];
            vk->queue_family = graphics_family;
            vk->present_queue_family = present_family;
            found = true;
            log_vk_note("using separate Vulkan graphics and present queues");
        } else if (!have_probe_surface && graphics_family != UINT32_MAX) {
            vk->physical_device = physical[p];
            vk->queue_family = graphics_family;
            vk->present_queue_family = graphics_family;
            found = true;
        }
        free(q_props);
    }
    free(physical);
    if (probe_surface != VK_NULL_HANDLE && vk->DestroySurfaceKHR) {
        vk->DestroySurfaceKHR(vk->instance, probe_surface, NULL);
    }
    if (!found) {
        if (have_probe_surface) {
            log_vk_note("no Vulkan graphics queue can present to the native window surface");
        }
        g1vk_vk_shutdown(ctx);
        return false;
    }

    uint32_t dev_ext_count = 0u;
    r = vk->EnumerateDeviceExtensionProperties(vk->physical_device, NULL, &dev_ext_count, NULL);
    VkExtensionProperties *dev_exts_available = NULL;
    if (r == VK_SUCCESS && dev_ext_count > 0u) {
        dev_exts_available = (VkExtensionProperties *)calloc(dev_ext_count, sizeof(*dev_exts_available));
        if (dev_exts_available) {
            r = vk->EnumerateDeviceExtensionProperties(vk->physical_device, NULL, &dev_ext_count, dev_exts_available);
            if (r != VK_SUCCESS) {
                free(dev_exts_available);
                dev_exts_available = NULL;
                dev_ext_count = 0u;
            }
        }
    }
    vk->has_khr_swapchain = extension_name_present(dev_exts_available, dev_ext_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    const char *enabled_device_extensions[1];
    uint32_t enabled_device_extension_count = 0u;
    if (vk->has_khr_swapchain) {
        enabled_device_extensions[enabled_device_extension_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    } else if (vk->has_khr_surface) {
        log_vk_note("VK_KHR_swapchain unavailable; window surfaces can be created but swapchain presentation is disabled");
    }
    free(dev_exts_available);

    float priorities[2] = { 1.0f, 1.0f };
    VkDeviceQueueCreateInfo qcis[2];
    memset(qcis, 0, sizeof(qcis));
    qcis[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qcis[0].queueFamilyIndex = vk->queue_family;
    qcis[0].queueCount = 1;
    qcis[0].pQueuePriorities = &priorities[0];
    uint32_t queue_create_count = 1u;
    if (vk->present_queue_family != vk->queue_family) {
        qcis[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qcis[1].queueFamilyIndex = vk->present_queue_family;
        qcis[1].queueCount = 1;
        qcis[1].pQueuePriorities = &priorities[1];
        queue_create_count = 2u;
    }

    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof(dci));
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = queue_create_count;
    dci.pQueueCreateInfos = qcis;
    dci.enabledExtensionCount = enabled_device_extension_count;
    dci.ppEnabledExtensionNames = enabled_device_extension_count ? enabled_device_extensions : NULL;

    r = vk->CreateDevice(vk->physical_device, &dci, NULL, &vk->device);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateDevice", r);
        g1vk_vk_shutdown(ctx);
        return false;
    }

    vk->DestroyDevice = (PFN_vkDestroyDevice)load_device(vk, "vkDestroyDevice");
    vk->GetDeviceQueue = (PFN_vkGetDeviceQueue)load_device(vk, "vkGetDeviceQueue");
    vk->DeviceWaitIdle = (PFN_vkDeviceWaitIdle)load_device(vk, "vkDeviceWaitIdle");
    vk->CreateBuffer = (PFN_vkCreateBuffer)load_device(vk, "vkCreateBuffer");
    vk->CreateImage = (PFN_vkCreateImage)load_device(vk, "vkCreateImage");
    vk->DestroyImage = (PFN_vkDestroyImage)load_device(vk, "vkDestroyImage");
    vk->GetImageMemoryRequirements = (PFN_vkGetImageMemoryRequirements)load_device(vk, "vkGetImageMemoryRequirements");
    vk->BindImageMemory = (PFN_vkBindImageMemory)load_device(vk, "vkBindImageMemory");
    vk->CreateSemaphore = (PFN_vkCreateSemaphore)load_device(vk, "vkCreateSemaphore");
    vk->DestroySemaphore = (PFN_vkDestroySemaphore)load_device(vk, "vkDestroySemaphore");
    vk->CreateImageView = (PFN_vkCreateImageView)load_device(vk, "vkCreateImageView");
    vk->DestroyImageView = (PFN_vkDestroyImageView)load_device(vk, "vkDestroyImageView");
    vk->CreateSampler = (PFN_vkCreateSampler)load_device(vk, "vkCreateSampler");
    vk->DestroySampler = (PFN_vkDestroySampler)load_device(vk, "vkDestroySampler");
    vk->CreateDescriptorSetLayout = (PFN_vkCreateDescriptorSetLayout)load_device(vk, "vkCreateDescriptorSetLayout");
    vk->DestroyDescriptorSetLayout = (PFN_vkDestroyDescriptorSetLayout)load_device(vk, "vkDestroyDescriptorSetLayout");
    vk->CreateDescriptorPool = (PFN_vkCreateDescriptorPool)load_device(vk, "vkCreateDescriptorPool");
    vk->DestroyDescriptorPool = (PFN_vkDestroyDescriptorPool)load_device(vk, "vkDestroyDescriptorPool");
    vk->AllocateDescriptorSets = (PFN_vkAllocateDescriptorSets)load_device(vk, "vkAllocateDescriptorSets");
    vk->UpdateDescriptorSets = (PFN_vkUpdateDescriptorSets)load_device(vk, "vkUpdateDescriptorSets");
    vk->CreateRenderPass = (PFN_vkCreateRenderPass)load_device(vk, "vkCreateRenderPass");
    vk->DestroyRenderPass = (PFN_vkDestroyRenderPass)load_device(vk, "vkDestroyRenderPass");
    vk->CreateFramebuffer = (PFN_vkCreateFramebuffer)load_device(vk, "vkCreateFramebuffer");
    vk->DestroyFramebuffer = (PFN_vkDestroyFramebuffer)load_device(vk, "vkDestroyFramebuffer");
    vk->DestroyBuffer = (PFN_vkDestroyBuffer)load_device(vk, "vkDestroyBuffer");
    vk->GetBufferMemoryRequirements = (PFN_vkGetBufferMemoryRequirements)load_device(vk, "vkGetBufferMemoryRequirements");
    vk->AllocateMemory = (PFN_vkAllocateMemory)load_device(vk, "vkAllocateMemory");
    vk->FreeMemory = (PFN_vkFreeMemory)load_device(vk, "vkFreeMemory");
    vk->BindBufferMemory = (PFN_vkBindBufferMemory)load_device(vk, "vkBindBufferMemory");
    vk->MapMemory = (PFN_vkMapMemory)load_device(vk, "vkMapMemory");
    vk->UnmapMemory = (PFN_vkUnmapMemory)load_device(vk, "vkUnmapMemory");
    vk->FlushMappedMemoryRanges = (PFN_vkFlushMappedMemoryRanges)load_device(vk, "vkFlushMappedMemoryRanges");
    vk->CreateCommandPool = (PFN_vkCreateCommandPool)load_device(vk, "vkCreateCommandPool");
    vk->DestroyCommandPool = (PFN_vkDestroyCommandPool)load_device(vk, "vkDestroyCommandPool");
    vk->AllocateCommandBuffers = (PFN_vkAllocateCommandBuffers)load_device(vk, "vkAllocateCommandBuffers");
    vk->FreeCommandBuffers = (PFN_vkFreeCommandBuffers)load_device(vk, "vkFreeCommandBuffers");
    vk->ResetCommandPool = (PFN_vkResetCommandPool)load_device(vk, "vkResetCommandPool");
    vk->BeginCommandBuffer = (PFN_vkBeginCommandBuffer)load_device(vk, "vkBeginCommandBuffer");
    vk->EndCommandBuffer = (PFN_vkEndCommandBuffer)load_device(vk, "vkEndCommandBuffer");
    vk->ResetCommandBuffer = (PFN_vkResetCommandBuffer)load_device(vk, "vkResetCommandBuffer");
    vk->CreateFence = (PFN_vkCreateFence)load_device(vk, "vkCreateFence");
    vk->DestroyFence = (PFN_vkDestroyFence)load_device(vk, "vkDestroyFence");
    vk->WaitForFences = (PFN_vkWaitForFences)load_device(vk, "vkWaitForFences");
    vk->ResetFences = (PFN_vkResetFences)load_device(vk, "vkResetFences");
    vk->QueueSubmit = (PFN_vkQueueSubmit)load_device(vk, "vkQueueSubmit");
    vk->QueueWaitIdle = (PFN_vkQueueWaitIdle)load_device(vk, "vkQueueWaitIdle");
    vk->CmdPipelineBarrier = (PFN_vkCmdPipelineBarrier)load_device(vk, "vkCmdPipelineBarrier");
    vk->CmdCopyBufferToImage = (PFN_vkCmdCopyBufferToImage)load_device(vk, "vkCmdCopyBufferToImage");
    vk->CmdClearColorImage = (PFN_vkCmdClearColorImage)load_device(vk, "vkCmdClearColorImage");
    vk->CmdBeginRenderPass = (PFN_vkCmdBeginRenderPass)load_device(vk, "vkCmdBeginRenderPass");
    vk->CmdEndRenderPass = (PFN_vkCmdEndRenderPass)load_device(vk, "vkCmdEndRenderPass");
    vk->CreateShaderModule = (PFN_vkCreateShaderModule)load_device(vk, "vkCreateShaderModule");
    vk->DestroyShaderModule = (PFN_vkDestroyShaderModule)load_device(vk, "vkDestroyShaderModule");
    vk->CreatePipelineLayout = (PFN_vkCreatePipelineLayout)load_device(vk, "vkCreatePipelineLayout");
    vk->DestroyPipelineLayout = (PFN_vkDestroyPipelineLayout)load_device(vk, "vkDestroyPipelineLayout");
    vk->CreateGraphicsPipelines = (PFN_vkCreateGraphicsPipelines)load_device(vk, "vkCreateGraphicsPipelines");
    vk->DestroyPipeline = (PFN_vkDestroyPipeline)load_device(vk, "vkDestroyPipeline");
    vk->CmdBindPipeline = (PFN_vkCmdBindPipeline)load_device(vk, "vkCmdBindPipeline");
    vk->CmdSetViewport = (PFN_vkCmdSetViewport)load_device(vk, "vkCmdSetViewport");
    vk->CmdSetScissor = (PFN_vkCmdSetScissor)load_device(vk, "vkCmdSetScissor");
    vk->CmdBindVertexBuffers = (PFN_vkCmdBindVertexBuffers)load_device(vk, "vkCmdBindVertexBuffers");
    vk->CmdBindIndexBuffer = (PFN_vkCmdBindIndexBuffer)load_device(vk, "vkCmdBindIndexBuffer");
    vk->CmdDraw = (PFN_vkCmdDraw)load_device(vk, "vkCmdDraw");
    vk->CmdDrawIndexed = (PFN_vkCmdDrawIndexed)load_device(vk, "vkCmdDrawIndexed");
    vk->CmdBindDescriptorSets = (PFN_vkCmdBindDescriptorSets)load_device(vk, "vkCmdBindDescriptorSets");
    if (vk->has_khr_swapchain) {
        vk->CreateSwapchainKHR = (PFN_vkCreateSwapchainKHR)load_device(vk, "vkCreateSwapchainKHR");
        vk->DestroySwapchainKHR = (PFN_vkDestroySwapchainKHR)load_device(vk, "vkDestroySwapchainKHR");
        vk->GetSwapchainImagesKHR = (PFN_vkGetSwapchainImagesKHR)load_device(vk, "vkGetSwapchainImagesKHR");
        vk->AcquireNextImageKHR = (PFN_vkAcquireNextImageKHR)load_device(vk, "vkAcquireNextImageKHR");
        vk->QueuePresentKHR = (PFN_vkQueuePresentKHR)load_device(vk, "vkQueuePresentKHR");
    }
    if (vk->has_khr_swapchain && (!vk->CreateSwapchainKHR || !vk->DestroySwapchainKHR || !vk->GetSwapchainImagesKHR ||
        !vk->AcquireNextImageKHR || !vk->QueuePresentKHR)) {
        vk->has_khr_swapchain = false;
        log_vk_note("VK_KHR_swapchain entry points unavailable; presentation disabled");
    }

    if (!vk->DestroyDevice || !vk->GetDeviceQueue || !vk->DeviceWaitIdle || !vk->CreateBuffer || !vk->CreateImage || !vk->DestroyImage ||
        !vk->GetImageMemoryRequirements || !vk->BindImageMemory || !vk->DestroyBuffer ||
        !vk->GetBufferMemoryRequirements || !vk->AllocateMemory || !vk->FreeMemory || !vk->BindBufferMemory ||
        !vk->MapMemory || !vk->UnmapMemory || !vk->CreateCommandPool || !vk->DestroyCommandPool ||
        !vk->AllocateCommandBuffers || !vk->FreeCommandBuffers || !vk->ResetCommandPool || !vk->BeginCommandBuffer ||
        !vk->EndCommandBuffer || !vk->ResetCommandBuffer || !vk->CreateFence || !vk->DestroyFence ||
        !vk->WaitForFences || !vk->ResetFences || !vk->QueueSubmit || !vk->QueueWaitIdle || !vk->CreateSemaphore ||
        !vk->DestroySemaphore || !vk->CreateImageView || !vk->DestroyImageView || !vk->CreateRenderPass || !vk->DestroyRenderPass ||
        !vk->CreateFramebuffer || !vk->DestroyFramebuffer || !vk->CreateSampler || !vk->DestroySampler ||
        !vk->CreateDescriptorSetLayout || !vk->DestroyDescriptorSetLayout || !vk->CreateDescriptorPool || !vk->DestroyDescriptorPool ||
        !vk->AllocateDescriptorSets || !vk->UpdateDescriptorSets || !vk->CmdPipelineBarrier || !vk->CmdCopyBufferToImage ||
        !vk->CmdClearColorImage || !vk->CmdBeginRenderPass || !vk->CmdEndRenderPass || !vk->CreateShaderModule ||
        !vk->DestroyShaderModule || !vk->CreatePipelineLayout || !vk->DestroyPipelineLayout || !vk->CreateGraphicsPipelines ||
        !vk->DestroyPipeline || !vk->CmdBindPipeline || !vk->CmdSetViewport || !vk->CmdSetScissor ||
        !vk->CmdBindVertexBuffers || !vk->CmdBindIndexBuffer || !vk->CmdDraw || !vk->CmdDrawIndexed || !vk->CmdBindDescriptorSets) {
        g1vk_vk_shutdown(ctx);
        return false;
    }

    vk->GetDeviceQueue(vk->device, vk->queue_family, 0, &vk->queue);
    if (vk->present_queue_family == vk->queue_family) {
        vk->present_queue = vk->queue;
    } else {
        vk->GetDeviceQueue(vk->device, vk->present_queue_family, 0, &vk->present_queue);
        if (!vk->present_queue) {
            log_vk_note("present queue retrieval failed; falling back to graphics queue");
            vk->present_queue = vk->queue;
            vk->present_queue_family = vk->queue_family;
        }
    }
    vk->GetPhysicalDeviceMemoryProperties(vk->physical_device, &vk->memory_properties);

    VkCommandPoolCreateInfo cpci;
    memset(&cpci, 0, sizeof(cpci));
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = vk->queue_family;
    r = vk->CreateCommandPool(vk->device, &cpci, NULL, &vk->command_pool);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateCommandPool", r);
        g1vk_vk_shutdown(ctx);
        return false;
    }

    VkCommandBufferAllocateInfo cbai;
    memset(&cbai, 0, sizeof(cbai));
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = vk->command_pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    r = vk->AllocateCommandBuffers(vk->device, &cbai, &vk->command_buffer);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkAllocateCommandBuffers", r);
        g1vk_vk_shutdown(ctx);
        return false;
    }

    VkFenceCreateInfo fci;
    memset(&fci, 0, sizeof(fci));
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    r = vk->CreateFence(vk->device, &fci, NULL, &vk->command_fence);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateFence", r);
        g1vk_vk_shutdown(ctx);
        return false;
    }

    vk->ready = true;
    return true;
}

bool g1vk_vk_init(G1VK_Context *ctx) {
    return g1vk_vk_init_common(ctx, NULL);
}

bool g1vk_vk_init_for_native(G1VK_Context *ctx, const G1VK_NativeWindow *native) {
    return g1vk_vk_init_common(ctx, native);
}

void g1vk_vk_shutdown(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (vk->device && vk->DeviceWaitIdle) {
        (void)vk->DeviceWaitIdle(vk->device);
    }
    if (ctx->texture_descriptor_pool && vk->DestroyDescriptorPool) {
        vk->DestroyDescriptorPool(vk->device, ctx->texture_descriptor_pool, NULL);
        ctx->texture_descriptor_pool = VK_NULL_HANDLE;
    }
    if (ctx->texture_set_layout && vk->DestroyDescriptorSetLayout) {
        vk->DestroyDescriptorSetLayout(vk->device, ctx->texture_set_layout, NULL);
        ctx->texture_set_layout = VK_NULL_HANDLE;
    }
    if (vk->device && vk->command_fence && vk->DestroyFence) {
        vk->DestroyFence(vk->device, vk->command_fence, NULL);
    }
    if (vk->device && vk->command_buffer && vk->command_pool && vk->FreeCommandBuffers) {
        vk->FreeCommandBuffers(vk->device, vk->command_pool, 1, &vk->command_buffer);
    }
    if (vk->device && vk->command_pool && vk->DestroyCommandPool) {
        vk->DestroyCommandPool(vk->device, vk->command_pool, NULL);
    }
    if (vk->device && vk->DestroyDevice) {
        vk->DestroyDevice(vk->device, NULL);
    }
    if (vk->instance && vk->DestroyInstance) {
        vk->DestroyInstance(vk->instance, NULL);
    }
    if (vk->libvulkan) {
        dlclose(vk->libvulkan);
    }
    memset(vk, 0, sizeof(*vk));
    vk->attempted = true;
}

G1VK_EXPORT bool g1vk_vk_backend_ready(G1VK_Context *ctx) {
    return ctx && ctx->vk.ready && ctx->vk.device && ctx->vk.queue && ctx->vk.command_pool && ctx->vk.command_buffer && ctx->vk.command_fence;
}

static bool immediate_submit_wait_enabled(void) {
    /* Perf9 deferred submit-fence waits by default.  That improved one
     * presentation microbenchmark, but it is unsafe with this backend's current
     * single command buffer plus single binary image_available/render_finished
     * semaphore pair.  Some WSI drivers leave the present wait pending long
     * enough that reusing the same synchronization objects can wedge the early
     * logo/fade sequence.
     *
     * Restore the known-safe behavior by default: wait for the submit fence
     * before queueing present.  The fast framebuffer-texture presenter remains
     * enabled, so scaled CPU-framebuffer scenes still avoid the expensive
     * full-window CPU conversion that caused the 26-29 FPS title screen.
     *
     * For A/B testing only, set G1VK_DEFER_SUBMIT_WAIT=1 or
     * G1VK_IMMEDIATE_SUBMIT_WAIT=0.
     */
    const char *defer = getenv("G1VK_DEFER_SUBMIT_WAIT");
    if (defer && *defer && strcmp(defer, "0") != 0) {
        return false;
    }
    const char *v = getenv("G1VK_IMMEDIATE_SUBMIT_WAIT");
    if (v && *v) {
        return strcmp(v, "0") != 0;
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_begin_oneshot(G1VK_Context *ctx) {
    if (!ctx || !g1vk_vk_backend_ready(ctx)) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (vk->command_recording) {
        return false;
    }
    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkWaitForFences", r);
        return false;
    }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkResetFences", r);
        return false;
    }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkResetCommandBuffer", r);
        return false;
    }
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkBeginCommandBuffer", r);
        return false;
    }
    vk->command_recording = true;
    return true;
}

G1VK_EXPORT bool g1vk_vk_submit_oneshot(G1VK_Context *ctx) {
    if (!ctx || !g1vk_vk_backend_ready(ctx) || !ctx->vk.command_recording) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    VkResult r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) {
        vk->command_recording = false;
        log_vk_failure("vkEndCommandBuffer", r);
        return false;
    }
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &vk->command_buffer;
    r = vk->QueueSubmit(vk->queue, 1, &si, vk->command_fence);
    vk->command_recording = false;
    if (r != VK_SUCCESS) {
        log_vk_failure("vkQueueSubmit", r);
        return false;
    }
    r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkWaitForFences(submit)", r);
        return false;
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_create_window_surface(G1VK_Context *ctx, const G1VK_NativeWindow *native, G1VK_VkWindowSurface *out) {
    if (!ctx || !native || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!g1vk_vk_init_for_native(ctx, native) || !ctx->vk.ready || !ctx->vk.has_khr_surface || !ctx->vk.DestroySurfaceKHR) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    VkResult r = VK_ERROR_EXTENSION_NOT_PRESENT;
    const G1VK_VulkanSurfaceProvider *provider = surface_provider_from_native(native);
    if (provider) {
        uint64_t surface_handle = 0u;
        if (!provider->create_surface(provider->userdata, (void *)vk->instance, &surface_handle) || surface_handle == 0u) {
            log_vk_note("Vulkan surface provider failed to create a surface");
            return false;
        }
        out->surface = (VkSurfaceKHR)surface_handle;
        r = VK_SUCCESS;
    } else if (native->platform == G1VK_NATIVE_PLATFORM_XLIB) {
        if (!vk->has_khr_xlib_surface || !vk->CreateXlibSurfaceKHR) {
            return false;
        }
        VkXlibSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        ci.dpy = native->display;
        ci.window = native->window;
        r = vk->CreateXlibSurfaceKHR(vk->instance, &ci, NULL, &out->surface);
    } else if (native->platform == G1VK_NATIVE_PLATFORM_XCB) {
        if (!vk->has_khr_xcb_surface || !vk->CreateXcbSurfaceKHR) {
            return false;
        }
        VkXcbSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
        ci.connection = native->display;
        ci.window = (uint32_t)native->window;
        r = vk->CreateXcbSurfaceKHR(vk->instance, &ci, NULL, &out->surface);
    } else if (native->platform == G1VK_NATIVE_PLATFORM_WAYLAND) {
        if (!vk->has_khr_wayland_surface || !vk->CreateWaylandSurfaceKHR) {
            return false;
        }
        VkWaylandSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        ci.display = native->display;
        ci.surface = native->surface;
        r = vk->CreateWaylandSurfaceKHR(vk->instance, &ci, NULL, &out->surface);
    } else if (native->platform == G1VK_NATIVE_PLATFORM_ANDROID) {
        if (!vk->has_khr_android_surface || !vk->CreateAndroidSurfaceKHR) {
            return false;
        }
        VkAndroidSurfaceCreateInfoKHR ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        ci.window = native->surface;
        r = vk->CreateAndroidSurfaceKHR(vk->instance, &ci, NULL, &out->surface);
    } else {
        return false;
    }
    if (r != VK_SUCCESS || out->surface == VK_NULL_HANDLE) {
        log_vk_failure("vkCreate*SurfaceKHR", r);
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->platform = native->platform;
    out->width = native->width;
    out->height = native->height;
    if (vk->GetPhysicalDeviceSurfaceSupportKHR) {
        VkBool32 supported = VK_FALSE;
        r = vk->GetPhysicalDeviceSurfaceSupportKHR(vk->physical_device, vk->present_queue_family, out->surface, &supported);
        if (r == VK_SUCCESS) {
            out->present_supported = supported == VK_TRUE;
            if (!out->present_supported) {
                log_vk_note("selected Vulkan present queue does not support this surface");
            }
        } else {
            log_vk_failure("vkGetPhysicalDeviceSurfaceSupportKHR", r);
        }
    }
    return true;
}


static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    if (v < lo) { return lo; }
    if (hi != 0u && v > hi) { return hi; }
    return v;
}

static void g1vk_vk_destroy_swapchain_only(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface) {
        return;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (vk->device && vk->DeviceWaitIdle) {
        (void)vk->DeviceWaitIdle(vk->device);
    }
    pipeline_cache_destroy_all(ctx, surface);
    if (vk->device && surface->simple_pipeline && vk->DestroyPipeline) {
        vk->DestroyPipeline(vk->device, surface->simple_pipeline, NULL);
        surface->simple_pipeline = VK_NULL_HANDLE;
    }
    if (vk->device && surface->simple_pipeline_layout && vk->DestroyPipelineLayout) {
        vk->DestroyPipelineLayout(vk->device, surface->simple_pipeline_layout, NULL);
        surface->simple_pipeline_layout = VK_NULL_HANDLE;
    }
    if (vk->device && surface->textured_pipeline && vk->DestroyPipeline) {
        vk->DestroyPipeline(vk->device, surface->textured_pipeline, NULL);
        surface->textured_pipeline = VK_NULL_HANDLE;
    }
    if (vk->device && surface->textured_pipeline_layout && vk->DestroyPipelineLayout) {
        vk->DestroyPipelineLayout(vk->device, surface->textured_pipeline_layout, NULL);
        surface->textured_pipeline_layout = VK_NULL_HANDLE;
    }
    surface->textured_pipeline_format = VK_FORMAT_UNDEFINED;
    surface->textured_pipeline_topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    surface->textured_pipeline_blend_enable = false;
    surface->textured_pipeline_blend_src = GL_ONE;
    surface->textured_pipeline_blend_dst = GL_ZERO;
    surface->textured_pipeline_color_mask[0] = GL_TRUE;
    surface->textured_pipeline_color_mask[1] = GL_TRUE;
    surface->textured_pipeline_color_mask[2] = GL_TRUE;
    surface->textured_pipeline_color_mask[3] = GL_TRUE;
    surface->textured_pipeline_env_op = G1VK_FAST_TEXENV_MODULATE;
    surface->simple_pipeline_format = VK_FORMAT_UNDEFINED;
    surface->simple_pipeline_topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    surface->simple_pipeline_blend_enable = false;
    surface->simple_pipeline_blend_src = GL_ONE;
    surface->simple_pipeline_blend_dst = GL_ZERO;
    surface->simple_pipeline_color_mask[0] = GL_TRUE;
    surface->simple_pipeline_color_mask[1] = GL_TRUE;
    surface->simple_pipeline_color_mask[2] = GL_TRUE;
    surface->simple_pipeline_color_mask[3] = GL_TRUE;
    if (vk->device && surface->framebuffers && vk->DestroyFramebuffer) {
        for (uint32_t i = 0; i < surface->image_count; ++i) {
            if (surface->framebuffers[i]) {
                vk->DestroyFramebuffer(vk->device, surface->framebuffers[i], NULL);
            }
        }
    }
    if (vk->device && surface->render_pass && vk->DestroyRenderPass) {
        vk->DestroyRenderPass(vk->device, surface->render_pass, NULL);
    }
    if (vk->device && surface->image_views && vk->DestroyImageView) {
        for (uint32_t i = 0; i < surface->image_count; ++i) {
            if (surface->image_views[i]) {
                vk->DestroyImageView(vk->device, surface->image_views[i], NULL);
            }
        }
    }
    if (vk->device && surface->image_available && vk->DestroySemaphore) {
        vk->DestroySemaphore(vk->device, surface->image_available, NULL);
    }
    if (vk->device && surface->render_finished && vk->DestroySemaphore) {
        vk->DestroySemaphore(vk->device, surface->render_finished, NULL);
    }
    if (vk->device && surface->swapchain && vk->DestroySwapchainKHR) {
        vk->DestroySwapchainKHR(vk->device, surface->swapchain, NULL);
    }
    g1vk_gpu_buffer_destroy(ctx, &surface->present_upload);
    free(surface->images);
    free(surface->image_views);
    free(surface->framebuffers);
    free(surface->image_present_ready);
    free(surface->image_layouts);
    surface->images = NULL;
    surface->image_views = NULL;
    surface->render_pass = VK_NULL_HANDLE;
    surface->framebuffers = NULL;
    surface->image_present_ready = NULL;
    surface->image_layouts = NULL;
    surface->image_count = 0u;
    surface->swapchain = VK_NULL_HANDLE;
    surface->image_available = VK_NULL_HANDLE;
    surface->render_finished = VK_NULL_HANDLE;
    surface->last_image_index = 0u;
    surface->swapchain_ready = false;
}

static VkSurfaceFormatKHR choose_surface_format(const VkSurfaceFormatKHR *formats, uint32_t count) {
    VkSurfaceFormatKHR chosen;
    chosen.format = VK_FORMAT_B8G8R8A8_UNORM;
    chosen.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    if (!formats || count == 0u) {
        return chosen;
    }
    if (count == 1u && formats[0].format == VK_FORMAT_UNDEFINED) {
        chosen.colorSpace = formats[0].colorSpace;
        return chosen;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return formats[i];
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (formats[i].format == VK_FORMAT_R8G8B8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return formats[i];
        }
    }
    return formats[0];
}

static VkPresentModeKHR choose_present_mode(const VkPresentModeKHR *modes, uint32_t count) {
    if (modes) {
        for (uint32_t i = 0; i < count; ++i) {
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
                return VK_PRESENT_MODE_MAILBOX_KHR;
            }
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) {
                return VK_PRESENT_MODE_FIFO_KHR;
            }
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

static uint32_t choose_composite_alpha(VkFlags supported) {
    const VkFlags candidates[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (supported & candidates[i]) {
            return candidates[i];
        }
    }
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

static bool create_swapchain_image_views(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    G1VK_VkDispatch *vk = &ctx->vk;
    surface->image_views = (VkImageView *)calloc(surface->image_count, sizeof(*surface->image_views));
    surface->image_present_ready = (uint8_t *)calloc(surface->image_count, sizeof(*surface->image_present_ready));
    surface->image_layouts = (VkImageLayout *)calloc(surface->image_count, sizeof(*surface->image_layouts));
    if (!surface->image_views || !surface->image_present_ready || !surface->image_layouts) {
        return false;
    }
    for (uint32_t i = 0; i < surface->image_count; ++i) {
        surface->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    for (uint32_t i = 0; i < surface->image_count; ++i) {
        VkImageViewCreateInfo ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ci.image = surface->images[i];
        ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ci.format = surface->image_format;
        ci.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
        ci.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
        ci.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
        ci.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
        ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ci.subresourceRange.baseMipLevel = 0u;
        ci.subresourceRange.levelCount = 1u;
        ci.subresourceRange.baseArrayLayer = 0u;
        ci.subresourceRange.layerCount = 1u;
        VkResult r = vk->CreateImageView(vk->device, &ci, NULL, &surface->image_views[i]);
        if (r != VK_SUCCESS) {
            log_vk_failure("vkCreateImageView(swapchain)", r);
            return false;
        }
    }
    return true;
}

static bool create_swapchain_render_targets(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface || surface->image_count == 0u || !surface->image_views) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!vk->CreateRenderPass || !vk->CreateFramebuffer) {
        return false;
    }

    VkAttachmentDescription color_attachment;
    memset(&color_attachment, 0, sizeof(color_attachment));
    color_attachment.format = surface->image_format;
    color_attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference color_ref;
    memset(&color_ref, 0, sizeof(color_ref));
    color_ref.attachment = 0u;
    color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass;
    memset(&subpass, 0, sizeof(subpass));
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1u;
    subpass.pColorAttachments = &color_ref;

    VkRenderPassCreateInfo rpci;
    memset(&rpci, 0, sizeof(rpci));
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1u;
    rpci.pAttachments = &color_attachment;
    rpci.subpassCount = 1u;
    rpci.pSubpasses = &subpass;
    VkResult r = vk->CreateRenderPass(vk->device, &rpci, NULL, &surface->render_pass);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateRenderPass(swapchain)", r);
        return false;
    }

    surface->framebuffers = (VkFramebuffer *)calloc(surface->image_count, sizeof(*surface->framebuffers));
    if (!surface->framebuffers) {
        vk->DestroyRenderPass(vk->device, surface->render_pass, NULL);
        surface->render_pass = VK_NULL_HANDLE;
        return false;
    }
    for (uint32_t i = 0u; i < surface->image_count; ++i) {
        VkImageView attachment = surface->image_views[i];
        VkFramebufferCreateInfo fbci;
        memset(&fbci, 0, sizeof(fbci));
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = surface->render_pass;
        fbci.attachmentCount = 1u;
        fbci.pAttachments = &attachment;
        fbci.width = surface->extent.width;
        fbci.height = surface->extent.height;
        fbci.layers = 1u;
        r = vk->CreateFramebuffer(vk->device, &fbci, NULL, &surface->framebuffers[i]);
        if (r != VK_SUCCESS) {
            log_vk_failure("vkCreateFramebuffer(swapchain)", r);
            return false;
        }
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_window_surface_ensure_swapchain(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t width, uint32_t height) {
    if (!ctx || !surface || surface->surface == VK_NULL_HANDLE) {
        return false;
    }
    if (!g1vk_vk_backend_ready(ctx)) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!surface->present_supported || !vk->has_khr_swapchain || !vk->CreateSwapchainKHR || !vk->GetSwapchainImagesKHR ||
        !vk->GetPhysicalDeviceSurfaceCapabilitiesKHR || !vk->GetPhysicalDeviceSurfaceFormatsKHR || !vk->GetPhysicalDeviceSurfacePresentModesKHR) {
        if (!surface->present_supported) {
            log_vk_note("swapchain unavailable: selected Vulkan queue cannot present to this surface");
        } else if (!vk->has_khr_swapchain || !vk->CreateSwapchainKHR || !vk->GetSwapchainImagesKHR) {
            log_vk_note("swapchain unavailable: VK_KHR_swapchain support or entry points missing");
        } else {
            log_vk_note("swapchain unavailable: Vulkan surface query entry points missing");
        }
        return false;
    }
    if (surface->swapchain_ready && surface->extent.width == width && surface->extent.height == height) {
        return true;
    }

    VkSurfaceCapabilitiesKHR caps;
    memset(&caps, 0, sizeof(caps));
    VkResult r = vk->GetPhysicalDeviceSurfaceCapabilitiesKHR(vk->physical_device, surface->surface, &caps);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", r);
        return false;
    }

    uint32_t format_count = 0u;
    r = vk->GetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, surface->surface, &format_count, NULL);
    if (r != VK_SUCCESS || format_count == 0u) {
        log_vk_failure("vkGetPhysicalDeviceSurfaceFormatsKHR(count)", r);
        return false;
    }
    VkSurfaceFormatKHR *formats = (VkSurfaceFormatKHR *)calloc(format_count, sizeof(*formats));
    if (!formats) {
        return false;
    }
    r = vk->GetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, surface->surface, &format_count, formats);
    if (r != VK_SUCCESS || format_count == 0u) {
        free(formats);
        log_vk_failure("vkGetPhysicalDeviceSurfaceFormatsKHR(list)", r);
        return false;
    }
    VkSurfaceFormatKHR chosen_format = choose_surface_format(formats, format_count);
    free(formats);

    uint32_t mode_count = 0u;
    r = vk->GetPhysicalDeviceSurfacePresentModesKHR(vk->physical_device, surface->surface, &mode_count, NULL);
    VkPresentModeKHR *modes = NULL;
    if (r == VK_SUCCESS && mode_count > 0u) {
        modes = (VkPresentModeKHR *)calloc(mode_count, sizeof(*modes));
        if (modes) {
            r = vk->GetPhysicalDeviceSurfacePresentModesKHR(vk->physical_device, surface->surface, &mode_count, modes);
            if (r != VK_SUCCESS) {
                free(modes);
                modes = NULL;
                mode_count = 0u;
            }
        }
    }
    VkPresentModeKHR present_mode = choose_present_mode(modes, mode_count);
    free(modes);

    VkExtent2D extent;
    if (caps.currentExtent.width != 0xffffffffu) {
        extent = caps.currentExtent;
    } else {
        extent.width = clamp_u32(width ? width : surface->width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = clamp_u32(height ? height : surface->height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0u || extent.height == 0u) {
        return false;
    }

    VkImageUsageFlags usage = 0u;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) {
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    if (usage == 0u) {
        usage = caps.supportedUsageFlags & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    }
    if (usage == 0u) {
        return false;
    }

    uint32_t image_count = caps.minImageCount + 1u;
    if (image_count < 2u) {
        image_count = 2u;
    }
    if (caps.maxImageCount > 0u && image_count > caps.maxImageCount) {
        image_count = caps.maxImageCount;
    }

    VkSwapchainKHR old_swapchain = surface->swapchain;
    VkImage *old_images = surface->images;
    VkImageView *old_views = surface->image_views;
    VkRenderPass old_render_pass = surface->render_pass;
    VkFramebuffer *old_framebuffers = surface->framebuffers;
    uint8_t *old_ready = surface->image_present_ready;
    VkImageLayout *old_layouts = surface->image_layouts;
    uint32_t old_count = surface->image_count;
    VkSemaphore old_image_available = surface->image_available;
    VkSemaphore old_render_finished = surface->render_finished;
    surface->swapchain = VK_NULL_HANDLE;
    surface->images = NULL;
    surface->image_views = NULL;
    surface->render_pass = VK_NULL_HANDLE;
    surface->framebuffers = NULL;
    surface->image_present_ready = NULL;
    surface->image_layouts = NULL;
    surface->image_count = 0u;
    surface->image_available = VK_NULL_HANDLE;
    surface->render_finished = VK_NULL_HANDLE;
    surface->swapchain_ready = false;

    VkSwapchainCreateInfoKHR ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.surface = surface->surface;
    ci.minImageCount = image_count;
    ci.imageFormat = chosen_format.format;
    ci.imageColorSpace = chosen_format.colorSpace;
    ci.imageExtent.width = extent.width;
    ci.imageExtent.height = extent.height;
    ci.imageArrayLayers = 1u;
    ci.imageUsage = usage;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    uint32_t queue_family_indices[2] = { vk->queue_family, vk->present_queue_family };
    if (vk->present_queue_family != vk->queue_family) {
        ci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        ci.queueFamilyIndexCount = 2u;
        ci.pQueueFamilyIndices = queue_family_indices;
    }
    ci.preTransform = caps.currentTransform ? caps.currentTransform : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    ci.compositeAlpha = choose_composite_alpha(caps.supportedCompositeAlpha);
    ci.presentMode = present_mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = old_swapchain;

    r = vk->CreateSwapchainKHR(vk->device, &ci, NULL, &surface->swapchain);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateSwapchainKHR", r);
        surface->swapchain = old_swapchain;
        surface->images = old_images;
        surface->image_views = old_views;
        surface->render_pass = old_render_pass;
        surface->framebuffers = old_framebuffers;
        surface->image_present_ready = old_ready;
        surface->image_layouts = old_layouts;
        surface->image_count = old_count;
        surface->image_available = old_image_available;
        surface->render_finished = old_render_finished;
        surface->swapchain_ready = old_swapchain != VK_NULL_HANDLE;
        return false;
    }

    if (old_framebuffers) {
        for (uint32_t i = 0; i < old_count; ++i) {
            if (old_framebuffers[i]) {
                vk->DestroyFramebuffer(vk->device, old_framebuffers[i], NULL);
            }
        }
    }
    if (old_render_pass) { vk->DestroyRenderPass(vk->device, old_render_pass, NULL); }
    if (old_views) {
        for (uint32_t i = 0; i < old_count; ++i) {
            if (old_views[i]) {
                vk->DestroyImageView(vk->device, old_views[i], NULL);
            }
        }
    }
    if (old_image_available) { vk->DestroySemaphore(vk->device, old_image_available, NULL); }
    if (old_render_finished) { vk->DestroySemaphore(vk->device, old_render_finished, NULL); }
    if (old_swapchain) { vk->DestroySwapchainKHR(vk->device, old_swapchain, NULL); }
    free(old_images);
    free(old_views);
    free(old_framebuffers);
    free(old_ready);
    free(old_layouts);

    r = vk->GetSwapchainImagesKHR(vk->device, surface->swapchain, &surface->image_count, NULL);
    if (r != VK_SUCCESS || surface->image_count == 0u) {
        log_vk_failure("vkGetSwapchainImagesKHR(count)", r);
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }
    surface->images = (VkImage *)calloc(surface->image_count, sizeof(*surface->images));
    if (!surface->images) {
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }
    r = vk->GetSwapchainImagesKHR(vk->device, surface->swapchain, &surface->image_count, surface->images);
    if (r != VK_SUCCESS || surface->image_count == 0u) {
        log_vk_failure("vkGetSwapchainImagesKHR(list)", r);
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }
    surface->image_format = chosen_format.format;
    surface->color_space = chosen_format.colorSpace;
    surface->extent = extent;
    surface->width = extent.width;
    surface->height = extent.height;
    if (!create_swapchain_image_views(ctx, surface)) {
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }
    if (!create_swapchain_render_targets(ctx, surface)) {
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }

    VkSemaphoreCreateInfo sci;
    memset(&sci, 0, sizeof(sci));
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    r = vk->CreateSemaphore(vk->device, &sci, NULL, &surface->image_available);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateSemaphore(image_available)", r);
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }
    r = vk->CreateSemaphore(vk->device, &sci, NULL, &surface->render_finished);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateSemaphore(render_finished)", r);
        g1vk_vk_destroy_swapchain_only(ctx, surface);
        return false;
    }

    surface->swapchain_ready = true;
    return true;
}

static bool submit_present_ready_barrier(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index) {
    G1VK_VkDispatch *vk = &ctx->vk;
    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(present)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(present)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(present)", r); return false; }

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(present)", r); return false; }

    VkImageMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = 0u;
    barrier.dstAccessMask = 0u;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = surface->images[image_index];
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0u;
    barrier.subresourceRange.levelCount = 1u;
    barrier.subresourceRange.baseArrayLayer = 0u;
    barrier.subresourceRange.layerCount = 1u;
    vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                           0u, 0u, NULL, 0u, NULL, 1u, &barrier);

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(present)", r); return false; }

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(present)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(present submit)", r); return false; }
    }
    return true;
}


static const char *present_scale_mode(void) {
    const char *m = getenv("G1VK_PRESENT_SCALE");
    return (m && *m) ? m : "keep-aspect";
}

static void compute_present_dest_rect(uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h,
                                      uint32_t *out_x, uint32_t *out_y, uint32_t *out_w, uint32_t *out_h);

static bool str_eq_ci(const char *a, const char *b) {
    if (!a || !b) { return false; }
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') { ca = (char)(ca - 'A' + 'a'); }
        if (cb >= 'A' && cb <= 'Z') { cb = (char)(cb - 'A' + 'a'); }
        if (ca != cb) { return false; }
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static void framebuffer_sample_rgba_nearest(const G1VK_Framebuffer *fb, uint32_t sx, uint32_t sy, VkFormat format, uint8_t *d) {
    if (sx >= fb->width) { sx = fb->width ? fb->width - 1u : 0u; }
    if (sy >= fb->height) { sy = fb->height ? fb->height - 1u : 0u; }
    const uint8_t *src = fb->color_rgba8 + (((size_t)sy * fb->width) + sx) * 4u;
    if (format == VK_FORMAT_B8G8R8A8_UNORM) {
        d[0] = src[2]; d[1] = src[1]; d[2] = src[0]; d[3] = src[3];
    } else {
        d[0] = src[0]; d[1] = src[1]; d[2] = src[2]; d[3] = src[3];
    }
}

static bool framebuffer_to_swapchain_region_bytes(const G1VK_Framebuffer *fb, VkFormat format, uint32_t width, uint32_t height,
                                                    uint32_t *x0_io, uint32_t *y0_io, uint32_t *x1_io, uint32_t *y1_io,
                                                    uint8_t **out, size_t *out_size) {
    if (!fb || !fb->color_rgba8 || !out || !out_size || !x0_io || !y0_io || !x1_io || !y1_io ||
        width == 0u || height == 0u || fb->width == 0u || fb->height == 0u) {
        return false;
    }

    const char *mode = present_scale_mode();
    bool stretch = str_eq_ci(mode, "stretch") || str_eq_ci(mode, "fill");
    bool integer = str_eq_ci(mode, "integer") || str_eq_ci(mode, "integer-scaling");

    /* Native-size stretch is the hot path. Preserve dirty-rectangle uploads for
     * the fixed 320x240 case to minimize CPU conversion and Vulkan transfer cost.
     */
    if (stretch || (width == fb->width && height == fb->height)) {
        uint32_t x0 = *x0_io;
        uint32_t y0 = *y0_io;
        uint32_t x1 = *x1_io;
        uint32_t y1 = *y1_io;
        if (x0 > width) { x0 = width; }
        if (y0 > height) { y0 = height; }
        if (x1 > width) { x1 = width; }
        if (y1 > height) { y1 = height; }
        if (x0 >= x1 || y0 >= y1) { return false; }
        uint32_t copy_width = x1 - x0;
        uint32_t copy_height = y1 - y0;
        uint64_t pixels64 = (uint64_t)copy_width * (uint64_t)copy_height;
        if (pixels64 > (uint64_t)SIZE_MAX / 4u) { return false; }
        size_t bytes = (size_t)pixels64 * 4u;
        uint8_t *dst = (uint8_t *)malloc(bytes);
        if (!dst) { return false; }
        for (uint32_t row = 0u; row < copy_height; ++row) {
            uint32_t dy = (height - y1) + row;
            uint32_t src_y;
            if (stretch && (width != fb->width || height != fb->height)) {
                src_y = fb->height - 1u - (uint32_t)(((uint64_t)dy * fb->height) / height);
            } else {
                src_y = height - 1u - dy;
            }
            for (uint32_t col = 0u; col < copy_width; ++col) {
                uint32_t dx = x0 + col;
                uint32_t src_x = stretch && (width != fb->width || height != fb->height) ?
                    (uint32_t)(((uint64_t)dx * fb->width) / width) : dx;
                framebuffer_sample_rgba_nearest(fb, src_x, src_y, format, dst + (((size_t)row * copy_width) + col) * 4u);
            }
        }
        *x0_io = x0; *y0_io = y0; *x1_io = x1; *y1_io = y1;
        *out = dst; *out_size = bytes;
        return true;
    }

    uint32_t dest_w = width;
    uint32_t dest_h = height;
    uint32_t dest_x = 0u;
    uint32_t dest_y = 0u;
    if (integer) {
        uint32_t sx = width / fb->width;
        uint32_t sy = height / fb->height;
        uint32_t sc = sx < sy ? sx : sy;
        if (sc == 0u) { sc = 1u; }
        dest_w = fb->width * sc;
        dest_h = fb->height * sc;
        if (dest_w > width) { dest_w = width; }
        if (dest_h > height) { dest_h = height; }
    } else { /* keep-aspect */
        uint64_t by_w_h = (uint64_t)width * (uint64_t)fb->height;
        uint64_t by_h_w = (uint64_t)height * (uint64_t)fb->width;
        if (by_w_h <= by_h_w) {
            dest_w = width;
            dest_h = (uint32_t)(((uint64_t)width * fb->height) / fb->width);
        } else {
            dest_h = height;
            dest_w = (uint32_t)(((uint64_t)height * fb->width) / fb->height);
        }
        if (dest_w == 0u) { dest_w = 1u; }
        if (dest_h == 0u) { dest_h = 1u; }
    }
    if (dest_w < width) { dest_x = (width - dest_w) / 2u; }
    if (dest_h < height) { dest_y = (height - dest_h) / 2u; }

    uint64_t pixels64 = (uint64_t)width * (uint64_t)height;
    if (pixels64 > (uint64_t)SIZE_MAX / 4u) { return false; }
    size_t bytes = (size_t)pixels64 * 4u;
    uint8_t *dst = (uint8_t *)calloc(1u, bytes);
    if (!dst) { return false; }
    /* Black/opaque bars. */
    for (uint64_t i = 0u; i < pixels64; ++i) { dst[i * 4u + 3u] = 255u; }

    for (uint32_t dy = 0u; dy < dest_h; ++dy) {
        uint32_t sy = fb->height - 1u - (uint32_t)(((uint64_t)dy * fb->height) / dest_h);
        uint32_t out_y = dest_y + dy;
        for (uint32_t dx = 0u; dx < dest_w; ++dx) {
            uint32_t sx = (uint32_t)(((uint64_t)dx * fb->width) / dest_w);
            uint32_t out_x = dest_x + dx;
            framebuffer_sample_rgba_nearest(fb, sx, sy, format, dst + (((size_t)out_y * width) + out_x) * 4u);
        }
    }
    *x0_io = 0u; *y0_io = 0u; *x1_io = width; *y1_io = height;
    *out = dst; *out_size = bytes;
    return true;
}

static void cmd_image_barrier(G1VK_VkDispatch *vk, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                              VkAccessFlags src_access, VkAccessFlags dst_access,
                              VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0u;
    barrier.subresourceRange.levelCount = 1u;
    barrier.subresourceRange.baseArrayLayer = 0u;
    barrier.subresourceRange.layerCount = 1u;
    vk->CmdPipelineBarrier(vk->command_buffer, src_stage, dst_stage, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
}




static uint32_t texture_mip_count(const G1VK_Texture *tex) {
    if (!tex || !tex->levels[0].defined || tex->levels[0].width <= 0 || tex->levels[0].height <= 0) {
        return 0u;
    }
    uint32_t n = 0u;
    for (uint32_t i = 0; i < G1VK_MAX_TEXTURE_LEVELS; ++i) {
        if (!tex->levels[i].defined || tex->levels[i].width <= 0 || tex->levels[i].height <= 0 || !tex->levels[i].pixels) {
            break;
        }
        n = i + 1u;
        if (tex->levels[i].width == 1 && tex->levels[i].height == 1) {
            break;
        }
    }
    return n ? n : 1u;
}

static void texture_pixel_to_rgba8(const uint8_t *src, GLenum format, uint8_t dst[4]) {
    switch (format) {
        case GL_ALPHA:
            dst[0] = 0u; dst[1] = 0u; dst[2] = 0u; dst[3] = src[0];
            break;
        case GL_LUMINANCE:
            dst[0] = src[0]; dst[1] = src[0]; dst[2] = src[0]; dst[3] = 255u;
            break;
        case GL_LUMINANCE_ALPHA:
            dst[0] = src[0]; dst[1] = src[0]; dst[2] = src[0]; dst[3] = src[1];
            break;
        case GL_RGB:
            dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255u;
            break;
        case GL_RGBA:
        default:
            dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = src[3];
            break;
    }
}

static size_t texture_format_components(GLenum format) {
    switch (format) {
        case GL_ALPHA:
        case GL_LUMINANCE: return 1u;
        case GL_LUMINANCE_ALPHA: return 2u;
        case GL_RGB: return 3u;
        case GL_RGBA: return 4u;
        default: return 0u;
    }
}

static bool build_texture_rgba_upload(const G1VK_Texture *tex, uint32_t mip_count, uint8_t **out_data, size_t *out_size, VkBufferImageCopy **out_regions) {
    size_t total = 0u;
    for (uint32_t level = 0u; level < mip_count; ++level) {
        const G1VK_TextureLevel *lvl = &tex->levels[level];
        total += (size_t)lvl->width * (size_t)lvl->height * 4u;
    }
    uint8_t *data = total ? (uint8_t *)malloc(total) : NULL;
    VkBufferImageCopy *regions = mip_count ? (VkBufferImageCopy *)calloc(mip_count, sizeof(*regions)) : NULL;
    if ((total && !data) || (mip_count && !regions)) {
        free(data); free(regions); return false;
    }
    size_t offset = 0u;
    for (uint32_t level = 0u; level < mip_count; ++level) {
        const G1VK_TextureLevel *lvl = &tex->levels[level];
        size_t comps = texture_format_components(lvl->format);
        if (comps == 0u || lvl->type != GL_UNSIGNED_BYTE || !lvl->pixels) {
            free(data); free(regions); return false;
        }
        regions[level].bufferOffset = (VkDeviceSize)offset;
        regions[level].bufferRowLength = 0u;
        regions[level].bufferImageHeight = 0u;
        regions[level].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        regions[level].imageSubresource.mipLevel = level;
        regions[level].imageSubresource.baseArrayLayer = 0u;
        regions[level].imageSubresource.layerCount = 1u;
        regions[level].imageExtent.width = (uint32_t)lvl->width;
        regions[level].imageExtent.height = (uint32_t)lvl->height;
        regions[level].imageExtent.depth = 1u;
        uint8_t *dst = data + offset;
        if (lvl->format == GL_RGBA && comps == 4u) {
            memcpy(dst, lvl->pixels, (size_t)lvl->width * (size_t)lvl->height * 4u);
        } else if (lvl->format == GL_RGB && comps == 3u) {
            for (GLsizei y = 0; y < lvl->height; ++y) {
                const uint8_t *src = lvl->pixels + (size_t)y * (size_t)lvl->width * 3u;
                uint8_t *row = dst + (size_t)y * (size_t)lvl->width * 4u;
                for (GLsizei x = 0; x < lvl->width; ++x) {
                    row[(size_t)x * 4u + 0u] = src[(size_t)x * 3u + 0u];
                    row[(size_t)x * 4u + 1u] = src[(size_t)x * 3u + 1u];
                    row[(size_t)x * 4u + 2u] = src[(size_t)x * 3u + 2u];
                    row[(size_t)x * 4u + 3u] = 255u;
                }
            }
        } else {
            for (GLsizei y = 0; y < lvl->height; ++y) {
                for (GLsizei x = 0; x < lvl->width; ++x) {
                    const uint8_t *src = lvl->pixels + ((size_t)y * (size_t)lvl->width + (size_t)x) * comps;
                    texture_pixel_to_rgba8(src, lvl->format, dst + ((size_t)y * (size_t)lvl->width + (size_t)x) * 4u);
                }
            }
        }
        offset += (size_t)lvl->width * (size_t)lvl->height * 4u;
    }
    *out_data = data;
    *out_size = total;
    *out_regions = regions;
    return true;
}

static bool texture_dirty_rect_full_level0(const G1VK_TextureLevel *lvl) {
    return !lvl || !lvl->dirty_valid ||
        (lvl->dirty_x0 <= 0 && lvl->dirty_y0 <= 0 && lvl->dirty_x1 >= lvl->width && lvl->dirty_y1 >= lvl->height);
}

static bool build_texture_rgba_dirty_upload_level0(const G1VK_Texture *tex, uint8_t **out_data, size_t *out_size, VkBufferImageCopy **out_regions) {
    if (!tex || !tex->levels[0].defined || !tex->levels[0].pixels || tex->levels[0].type != GL_UNSIGNED_BYTE ||
        !tex->levels[0].dirty_valid || texture_dirty_rect_full_level0(&tex->levels[0])) {
        return false;
    }
    const G1VK_TextureLevel *lvl = &tex->levels[0];
    size_t comps = texture_format_components(lvl->format);
    if (comps == 0u) { return false; }
    GLsizei x0 = lvl->dirty_x0, y0 = lvl->dirty_y0, x1 = lvl->dirty_x1, y1 = lvl->dirty_y1;
    if (x0 < 0) { x0 = 0; }
    if (y0 < 0) { y0 = 0; }
    if (x1 > lvl->width) { x1 = lvl->width; }
    if (y1 > lvl->height) { y1 = lvl->height; }
    if (x1 <= x0 || y1 <= y0) { return false; }
    uint32_t w = (uint32_t)(x1 - x0);
    uint32_t h = (uint32_t)(y1 - y0);
    size_t total = (size_t)w * (size_t)h * 4u;
    uint8_t *data = total ? (uint8_t *)malloc(total) : NULL;
    VkBufferImageCopy *region = (VkBufferImageCopy *)calloc(1u, sizeof(*region));
    if ((total && !data) || !region) { free(data); free(region); return false; }
    if (lvl->format == GL_RGBA && comps == 4u) {
        for (uint32_t y = 0u; y < h; ++y) {
            const uint8_t *src = lvl->pixels + (((size_t)(y0 + (GLsizei)y) * (size_t)lvl->width + (size_t)x0) * 4u);
            memcpy(data + (size_t)y * (size_t)w * 4u, src, (size_t)w * 4u);
        }
    } else if (lvl->format == GL_RGB && comps == 3u) {
        for (uint32_t y = 0u; y < h; ++y) {
            const uint8_t *src = lvl->pixels + (((size_t)(y0 + (GLsizei)y) * (size_t)lvl->width + (size_t)x0) * 3u);
            uint8_t *row = data + (size_t)y * (size_t)w * 4u;
            for (uint32_t x = 0u; x < w; ++x) {
                row[(size_t)x * 4u + 0u] = src[(size_t)x * 3u + 0u];
                row[(size_t)x * 4u + 1u] = src[(size_t)x * 3u + 1u];
                row[(size_t)x * 4u + 2u] = src[(size_t)x * 3u + 2u];
                row[(size_t)x * 4u + 3u] = 255u;
            }
        }
    } else {
        for (uint32_t y = 0u; y < h; ++y) {
            for (uint32_t x = 0u; x < w; ++x) {
                const uint8_t *src = lvl->pixels + (((size_t)(y0 + (GLsizei)y) * (size_t)lvl->width + (size_t)(x0 + (GLsizei)x)) * comps);
                texture_pixel_to_rgba8(src, lvl->format, data + ((size_t)y * (size_t)w + (size_t)x) * 4u);
            }
        }
    }
    region[0].bufferOffset = 0u;
    region[0].bufferRowLength = 0u;
    region[0].bufferImageHeight = 0u;
    region[0].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region[0].imageSubresource.mipLevel = 0u;
    region[0].imageSubresource.baseArrayLayer = 0u;
    region[0].imageSubresource.layerCount = 1u;
    region[0].imageOffset.x = x0;
    region[0].imageOffset.y = y0;
    region[0].imageOffset.z = 0;
    region[0].imageExtent.width = w;
    region[0].imageExtent.height = h;
    region[0].imageExtent.depth = 1u;
    *out_data = data;
    *out_size = total;
    *out_regions = region;
    return true;
}

static void texture_clear_upload_dirty_rects(G1VK_Texture *tex, uint32_t mip_count) {
    if (!tex) { return; }
    if (mip_count > G1VK_MAX_TEXTURE_LEVELS) { mip_count = G1VK_MAX_TEXTURE_LEVELS; }
    for (uint32_t i = 0u; i < mip_count; ++i) {
        tex->levels[i].dirty_valid = false;
        tex->levels[i].dirty_x0 = tex->levels[i].dirty_y0 = tex->levels[i].dirty_x1 = tex->levels[i].dirty_y1 = 0;
    }
}

static bool env_flag_enabled(const char *name) {
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

static VkFilter texture_filter_to_vk(GLenum filter) {
    return (filter == GL_NEAREST || filter == GL_NEAREST_MIPMAP_NEAREST || filter == GL_NEAREST_MIPMAP_LINEAR) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

static VkFilter texture_min_filter_to_vk_compat(const G1VK_Texture *tex, uint32_t mip_count) {
    if (!tex) {
        return VK_FILTER_NEAREST;
    }
    /* GLES1's default min filter is GL_NEAREST_MIPMAP_LINEAR.  The Caanoo/Pollux
     * stack and Mesa path used by these games effectively render ordinary
     * single-level 2D assets with linear filtering.  If we pass the literal
     * default to Vulkan while only level 0 exists, minified UI textures become
     * visibly nearest-sampled/blocky.  Keep explicit GL_NEAREST exact, but make
     * the default one-level mipmapped filter match the observed legacy behavior.
     */
    if (!env_flag_enabled("G1VK_STRICT_MIPMAP_MIN_FILTER") && mip_count <= 1u &&
        tex->min_filter == GL_NEAREST_MIPMAP_LINEAR) {
        return VK_FILTER_LINEAR;
    }
    return texture_filter_to_vk(tex->min_filter);
}

static VkSamplerMipmapMode texture_mipmap_mode_to_vk(GLenum filter) {
    return (filter == GL_NEAREST_MIPMAP_NEAREST || filter == GL_LINEAR_MIPMAP_NEAREST) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

static VkSamplerAddressMode texture_wrap_to_vk(GLenum wrap) {
    return wrap == GL_CLAMP_TO_EDGE ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

static uint64_t g1vk_fnv1a64(const void *data, size_t size) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0u; i < size; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h ? h : 1ull;
}

static bool deferred_texture_uploads_enabled(void) {
    const char *v = getenv("G1VK_IMMEDIATE_TEXTURE_UPLOADS");
    return !(v && *v && strcmp(v, "0") != 0);
}

static bool texture_upload_hash_enabled(size_t upload_size) {
    const char *v = getenv("G1VK_TEXTURE_UPLOAD_HASH_BYTES");
    unsigned long long limit = 262144ull;
    if (v && *v) {
        char *endp = NULL;
        unsigned long long parsed = strtoull(v, &endp, 10);
        if (endp != v) {
            limit = parsed;
        }
    }
    return limit != 0ull && (unsigned long long)upload_size <= limit;
}

static bool texture_gpu_state_reusable(const G1VK_Texture *tex, uint32_t mip_count) {
    return tex && tex->gpu.valid && tex->gpu.image && tex->gpu.view && tex->gpu.sampler &&
        tex->levels[0].defined &&
        tex->gpu.width == (uint32_t)tex->levels[0].width &&
        tex->gpu.height == (uint32_t)tex->levels[0].height &&
        tex->gpu.mip_levels == mip_count &&
        tex->gpu.format == VK_FORMAT_R8G8B8A8_UNORM &&
        tex->gpu.min_filter == tex->min_filter && tex->gpu.mag_filter == tex->mag_filter &&
        tex->gpu.wrap_s == tex->wrap_s && tex->gpu.wrap_t == tex->wrap_t;
}

static bool texture_has_pending_shadow_pixels(const G1VK_Texture *tex) {
    if (!tex) { return false; }
    if (tex->gpu.shadow_update_serial != tex->shadow_update_serial) {
        return true;
    }
    for (uint32_t i = 0u; i < G1VK_MAX_TEXTURE_LEVELS; ++i) {
        if (tex->levels[i].dirty_valid) {
            return true;
        }
    }
    return false;
}

static bool ensure_texture_descriptors(G1VK_Context *ctx) {
    G1VK_VkDispatch *vk = &ctx->vk;
    if (ctx->texture_set_layout && ctx->texture_descriptor_pool) {
        return true;
    }
    if (!ctx->texture_set_layout) {
        VkDescriptorSetLayoutBinding binding;
        memset(&binding, 0, sizeof(binding));
        binding.binding = 0u;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1u;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.bindingCount = 1u;
        ci.pBindings = &binding;
        VkResult r = vk->CreateDescriptorSetLayout(vk->device, &ci, NULL, &ctx->texture_set_layout);
        if (r != VK_SUCCESS) { log_vk_failure("vkCreateDescriptorSetLayout(texture)", r); return false; }
    }
    if (!ctx->texture_descriptor_pool) {
        VkDescriptorPoolSize ps;
        memset(&ps, 0, sizeof(ps));
        ps.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        ps.descriptorCount = 256u;
        VkDescriptorPoolCreateInfo ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        ci.maxSets = 256u;
        ci.poolSizeCount = 1u;
        ci.pPoolSizes = &ps;
        VkResult r = vk->CreateDescriptorPool(vk->device, &ci, NULL, &ctx->texture_descriptor_pool);
        if (r != VK_SUCCESS) { log_vk_failure("vkCreateDescriptorPool(texture)", r); return false; }
    }
    return true;
}

G1VK_EXPORT void g1vk_vk_texture_destroy(G1VK_Context *ctx, G1VK_Texture *tex) {
    if (!ctx || !tex || !ctx->vk.ready) {
        if (tex) { memset(&tex->gpu, 0, sizeof(tex->gpu)); tex->gpu_dirty = true; }
        return;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (tex->gpu.sampler && vk->DestroySampler) { vk->DestroySampler(vk->device, tex->gpu.sampler, NULL); }
    if (tex->gpu.view && vk->DestroyImageView) { vk->DestroyImageView(vk->device, tex->gpu.view, NULL); }
    if (tex->gpu.image && vk->DestroyImage) { vk->DestroyImage(vk->device, tex->gpu.image, NULL); }
    if (tex->gpu.memory && vk->FreeMemory) { vk->FreeMemory(vk->device, tex->gpu.memory, NULL); }
    VkDescriptorSet keep_set = tex->gpu.descriptor_set;
    memset(&tex->gpu, 0, sizeof(tex->gpu));
    tex->gpu.descriptor_set = keep_set; /* descriptor pools own set lifetime */
    tex->gpu_dirty = true;
}

G1VK_EXPORT bool g1vk_vk_texture_ensure(G1VK_Context *ctx, G1VK_Texture *tex) {
    if (!ctx || !tex || !ctx->vk.ready || !tex->alive || !tex->levels[0].defined || !tex->levels[0].pixels) {
        return false;
    }
    if (tex->gpu.valid && !tex->gpu_dirty) {
        return true;
    }
    uint64_t prof_begin = g1vk_profile_now_ns();
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!ensure_texture_descriptors(ctx)) {
        return false;
    }
    uint32_t mip_count = texture_mip_count(tex);
    if (mip_count == 0u) {
        return false;
    }
    bool reusable_image = texture_gpu_state_reusable(tex, mip_count);
    if (reusable_image && !texture_has_pending_shadow_pixels(tex)) {
        tex->gpu_dirty = false;
        return true;
    }
    if (reusable_image && deferred_texture_uploads_enabled()) {
        /* Queue-time validation only.  The dirty pixels are batched into the
         * eglSwapBuffers render submit so a frame with several dynamic 512x512
         * textures does not pay several transfer submits/fence waits.
         */
        return true;
    }
    uint8_t *upload = NULL;
    size_t upload_size = 0u;
    VkBufferImageCopy *regions = NULL;
    if (!build_texture_rgba_upload(tex, mip_count, &upload, &upload_size, &regions)) {
        return false;
    }
    uint64_t upload_hash = g1vk_fnv1a64(upload, upload_size);
    if (reusable_image && tex->gpu.content_hash == upload_hash && tex->gpu.content_bytes == (uint64_t)upload_size) {
        free(upload);
        free(regions);
        tex->gpu_dirty = false;
        tex->gpu.shadow_update_serial = tex->shadow_update_serial;
        texture_clear_upload_dirty_rects(tex, mip_count);
        return true;
    }
    if (reusable_image && deferred_texture_uploads_enabled()) {
        /* Existing image/descriptors are usable for queueing.  Upload the dirty
         * pixels once at eglSwapBuffers, folded into the render submit, instead
         * of doing a blocking one-shot transfer per texture per draw.
         */
        free(upload);
        free(regions);
        return true;
    }
    G1VK_GpuBuffer *staging = &ctx->texture_upload_staging;
    bool ok = g1vk_gpu_buffer_upload(ctx, staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, upload, upload_size);
    free(upload);
    if (!ok) { free(regions); return false; }

    if (reusable_image) {
        if (!g1vk_vk_begin_oneshot(ctx)) { free(regions); return false; }
        VkImageMemoryBarrier barrier;
        memset(&barrier, 0, sizeof(barrier));
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = tex->gpu.image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0u;
        barrier.subresourceRange.levelCount = mip_count;
        barrier.subresourceRange.baseArrayLayer = 0u;
        barrier.subresourceRange.layerCount = 1u;
        vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
        vk->CmdCopyBufferToImage(vk->command_buffer, staging->buffer, tex->gpu.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_count, regions);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
        if (!g1vk_vk_submit_oneshot(ctx)) { free(regions); return false; }
        free(regions);
        tex->gpu_dirty = false;
        texture_clear_upload_dirty_rects(tex, mip_count);
        tex->gpu.content_hash = upload_hash;
        tex->gpu.content_bytes = (uint64_t)upload_size;
        tex->gpu.shadow_update_serial = tex->shadow_update_serial;
        {
            uint64_t prof_end = g1vk_profile_now_ns();
            g1vk_profile_note_texture_gpu_upload(ctx, upload_size, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
        }
        return true;
    }

    g1vk_vk_texture_destroy(ctx, tex);
    VkDescriptorSet old_set = tex->gpu.descriptor_set;
    tex->gpu.descriptor_set = old_set;

    VkImageCreateInfo ici;
    memset(&ici, 0, sizeof(ici));
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent.width = (uint32_t)tex->levels[0].width;
    ici.extent.height = (uint32_t)tex->levels[0].height;
    ici.extent.depth = 1u;
    ici.mipLevels = mip_count;
    ici.arrayLayers = 1u;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vk->CreateImage(vk->device, &ici, NULL, &tex->gpu.image);
    if (r != VK_SUCCESS) { log_vk_failure("vkCreateImage(texture)", r); goto fail; }
    VkMemoryRequirements req;
    memset(&req, 0, sizeof(req));
    vk->GetImageMemoryRequirements(vk->device, tex->gpu.image, &req);
    uint32_t memtype = 0u;
    if (!find_memory_type_preferred(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &memtype)) {
        goto fail;
    }
    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = memtype;
    r = vk->AllocateMemory(vk->device, &mai, NULL, &tex->gpu.memory);
    if (r != VK_SUCCESS) { log_vk_failure("vkAllocateMemory(texture)", r); goto fail; }
    r = vk->BindImageMemory(vk->device, tex->gpu.image, tex->gpu.memory, 0u);
    if (r != VK_SUCCESS) { log_vk_failure("vkBindImageMemory(texture)", r); goto fail; }

    if (!g1vk_vk_begin_oneshot(ctx)) { goto fail; }
    VkImageMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = 0u;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = tex->gpu.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0u;
    barrier.subresourceRange.levelCount = mip_count;
    barrier.subresourceRange.baseArrayLayer = 0u;
    barrier.subresourceRange.layerCount = 1u;
    vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
    vk->CmdCopyBufferToImage(vk->command_buffer, staging->buffer, tex->gpu.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_count, regions);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
    if (!g1vk_vk_submit_oneshot(ctx)) { goto fail; }
    free(regions);
    regions = NULL;

    VkImageViewCreateInfo vci;
    memset(&vci, 0, sizeof(vci));
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = tex->gpu.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_R8G8B8A8_UNORM;
    vci.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
    vci.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
    vci.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
    vci.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.baseMipLevel = 0u;
    vci.subresourceRange.levelCount = mip_count;
    vci.subresourceRange.baseArrayLayer = 0u;
    vci.subresourceRange.layerCount = 1u;
    r = vk->CreateImageView(vk->device, &vci, NULL, &tex->gpu.view);
    if (r != VK_SUCCESS) { log_vk_failure("vkCreateImageView(texture)", r); goto fail; }

    VkSamplerCreateInfo sci;
    memset(&sci, 0, sizeof(sci));
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = texture_filter_to_vk(tex->mag_filter);
    sci.minFilter = texture_min_filter_to_vk_compat(tex, mip_count);
    sci.mipmapMode = texture_mipmap_mode_to_vk(tex->min_filter);
    sci.addressModeU = texture_wrap_to_vk(tex->wrap_s);
    sci.addressModeV = texture_wrap_to_vk(tex->wrap_t);
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxAnisotropy = 1.0f;
    sci.minLod = 0.0f;
    sci.maxLod = (float)(mip_count > 0u ? mip_count - 1u : 0u);
    sci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    r = vk->CreateSampler(vk->device, &sci, NULL, &tex->gpu.sampler);
    if (r != VK_SUCCESS) { log_vk_failure("vkCreateSampler(texture)", r); goto fail; }

    if (!tex->gpu.descriptor_set) {
        VkDescriptorSetAllocateInfo ai;
        memset(&ai, 0, sizeof(ai));
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = ctx->texture_descriptor_pool;
        ai.descriptorSetCount = 1u;
        ai.pSetLayouts = &ctx->texture_set_layout;
        r = vk->AllocateDescriptorSets(vk->device, &ai, &tex->gpu.descriptor_set);
        if (r != VK_SUCCESS) { log_vk_failure("vkAllocateDescriptorSets(texture)", r); goto fail; }
    }
    VkDescriptorImageInfo di;
    memset(&di, 0, sizeof(di));
    di.sampler = tex->gpu.sampler;
    di.imageView = tex->gpu.view;
    di.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet w;
    memset(&w, 0, sizeof(w));
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = tex->gpu.descriptor_set;
    w.dstBinding = 0u;
    w.descriptorCount = 1u;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &di;
    vk->UpdateDescriptorSets(vk->device, 1u, &w, 0u, NULL);
    tex->gpu.width = (uint32_t)tex->levels[0].width;
    tex->gpu.height = (uint32_t)tex->levels[0].height;
    tex->gpu.mip_levels = mip_count;
    tex->gpu.format = VK_FORMAT_R8G8B8A8_UNORM;
    tex->gpu.min_filter = tex->min_filter;
    tex->gpu.mag_filter = tex->mag_filter;
    tex->gpu.wrap_s = tex->wrap_s;
    tex->gpu.wrap_t = tex->wrap_t;
    tex->gpu.valid = true;
    tex->gpu.content_hash = upload_hash;
    tex->gpu.content_bytes = (uint64_t)upload_size;
    tex->gpu.shadow_update_serial = tex->shadow_update_serial;
    tex->gpu_dirty = false;
    texture_clear_upload_dirty_rects(tex, mip_count);
    {
        uint64_t prof_end = g1vk_profile_now_ns();
        g1vk_profile_note_texture_gpu_upload(ctx, upload_size, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
    }
    return true;

fail:
    free(regions);
    g1vk_vk_texture_destroy(ctx, tex);
    return false;
}

static const uint32_t g1vk_simple_vert_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x00000064, 0x00000000, 0x00020011, 0x00000001, 0x0003000e, 0x00000000, 0x00000001, 0x0009000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x0000000c, 0x00000007, 0x00000008, 0x00000009, 0x00040005, 0x00000001, 0x6e69616d, 0x00000000, 0x00040005, 0x00000007, 0x705f6e69, 0x0000736f, 0x00040005, 0x00000008, 0x635f6e69, 0x00006c6f, 0x00040005, 0x00000009, 0x5f74756f, 0x006c6f63, 0x00060005, 0x0000000a, 0x505f6c67, 0x65567265, 0x78657472, 0x00000000, 0x00060006, 0x0000000a, 0x00000000, 0x505f6c67, 0x7469736f, 0x006e6f69, 0x00040047, 0x00000007, 0x0000001e, 0x00000000, 0x00040047, 0x00000008, 0x0000001e, 0x00000001, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00050048, 0x0000000a, 0x00000000, 0x0000000b, 0x00000000, 0x00030047, 0x0000000a, 0x00000002, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000004, 0x00000020, 0x00040017, 0x00000005, 0x00000004, 0x00000004, 0x00040020, 0x00000006, 0x00000001, 0x00000005, 0x0004003b, 0x00000006, 0x00000007, 0x00000001, 0x0004003b, 0x00000006, 0x00000008, 0x00000001, 0x00040020, 0x0000000f, 0x00000003, 0x00000005, 0x0004003b, 0x0000000f, 0x00000009, 0x00000003, 0x0003001e, 0x0000000a, 0x00000005, 0x00040020, 0x0000000b, 0x00000003, 0x0000000a, 0x0004003b, 0x0000000b, 0x0000000c, 0x00000003, 0x00040015, 0x0000000d, 0x00000020, 0x00000001, 0x0004002b, 0x0000000d, 0x0000000e, 0x00000000, 0x00050036, 0x00000002, 0x00000001, 0x00000000, 0x00000003, 0x000200f8, 0x00000010, 0x0004003d, 0x00000005, 0x00000011, 0x00000007, 0x00050051, 0x00000004, 0x00000014, 0x00000011, 0x00000000, 0x00050051, 0x00000004, 0x00000015, 0x00000011, 0x00000001, 0x0004007f, 0x00000004, 0x00000016, 0x00000015, 0x00050051, 0x00000004, 0x00000017, 0x00000011, 0x00000002, 0x00050051, 0x00000004, 0x00000018, 0x00000011, 0x00000003, 0x00070050, 0x00000005, 0x00000019, 0x00000014, 0x00000016, 0x00000017, 0x00000018, 0x00050041, 0x0000000f, 0x00000012, 0x0000000c, 0x0000000e, 0x0003003e, 0x00000012, 0x00000019, 0x0004003d, 0x00000005, 0x00000013, 0x00000008, 0x0003003e, 0x00000009, 0x00000013, 0x000100fd, 0x00010038
};

static const uint32_t g1vk_simple_frag_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x00000032, 0x00000000, 0x00020011, 0x00000001, 0x0003000e, 0x00000000, 0x00000001, 0x0007000f, 0x00000004, 0x00000001, 0x6e69616d, 0x00000000, 0x00000007, 0x00000009, 0x00030010, 0x00000001, 0x00000007, 0x00040005, 0x00000001, 0x6e69616d, 0x00000000, 0x00050005, 0x00000007, 0x635f6e69, 0x726f6c6f, 0x00000000, 0x00050005, 0x00000009, 0x5f74756f, 0x6f6c6f63, 0x00000072, 0x00040047, 0x00000007, 0x0000001e, 0x00000000, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000004, 0x00000020, 0x00040017, 0x00000005, 0x00000004, 0x00000004, 0x00040020, 0x00000006, 0x00000001, 0x00000005, 0x0004003b, 0x00000006, 0x00000007, 0x00000001, 0x00040020, 0x00000008, 0x00000003, 0x00000005, 0x0004003b, 0x00000008, 0x00000009, 0x00000003, 0x00050036, 0x00000002, 0x00000001, 0x00000000, 0x00000003, 0x000200f8, 0x0000000a, 0x0004003d, 0x00000005, 0x0000000b, 0x00000007, 0x0003003e, 0x00000009, 0x0000000b, 0x000100fd, 0x00010038
};

static const uint32_t g1vk_textured_vert_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x00000050, 0x00000000, 0x00020011, 0x00000001, 0x0003000e, 0x00000000, 0x00000001, 0x000b000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x00000010, 0x00000007, 0x00000008, 0x00000009, 0x0000000a, 0x0000000d, 0x00040005, 0x00000001, 0x6e69616d, 0x00000000, 0x00040005, 0x00000007, 0x705f6e69, 0x0000736f, 0x00040005, 0x00000008, 0x635f6e69, 0x00006c6f, 0x00040005, 0x00000009, 0x745f6e69, 0x00007865, 0x00040005, 0x0000000a, 0x5f74756f, 0x006c6f63, 0x00040005, 0x0000000d, 0x5f74756f, 0x00007675, 0x00060005, 0x0000000e, 0x505f6c67, 0x65567265, 0x78657472, 0x00000000, 0x00060006, 0x0000000e, 0x00000000, 0x505f6c67, 0x7469736f, 0x006e6f69, 0x00040047, 0x00000007, 0x0000001e, 0x00000000, 0x00040047, 0x00000008, 0x0000001e, 0x00000001, 0x00040047, 0x00000009, 0x0000001e, 0x00000002, 0x00040047, 0x0000000a, 0x0000001e, 0x00000000, 0x00040047, 0x0000000d, 0x0000001e, 0x00000001, 0x00050048, 0x0000000e, 0x00000000, 0x0000000b, 0x00000000, 0x00030047, 0x0000000e, 0x00000002, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000004, 0x00000020, 0x00040017, 0x00000005, 0x00000004, 0x00000004, 0x00040017, 0x0000000b, 0x00000004, 0x00000002, 0x00040020, 0x00000006, 0x00000001, 0x00000005, 0x0004003b, 0x00000006, 0x00000007, 0x00000001, 0x0004003b, 0x00000006, 0x00000008, 0x00000001, 0x0004003b, 0x00000006, 0x00000009, 0x00000001, 0x00040020, 0x00000013, 0x00000003, 0x00000005, 0x0004003b, 0x00000013, 0x0000000a, 0x00000003, 0x00040020, 0x0000000c, 0x00000003, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000003, 0x0003001e, 0x0000000e, 0x00000005, 0x00040020, 0x0000000f, 0x00000003, 0x0000000e, 0x0004003b, 0x0000000f, 0x00000010, 0x00000003, 0x00040015, 0x00000011, 0x00000020, 0x00000001, 0x0004002b, 0x00000011, 0x00000012, 0x00000000, 0x00050036, 0x00000002, 0x00000001, 0x00000000, 0x00000003, 0x000200f8, 0x00000014, 0x0004003d, 0x00000005, 0x00000015, 0x00000007, 0x00050051, 0x00000004, 0x0000001c, 0x00000015, 0x00000000, 0x00050051, 0x00000004, 0x0000001d, 0x00000015, 0x00000001, 0x0004007f, 0x00000004, 0x0000001e, 0x0000001d, 0x00050051, 0x00000004, 0x0000001f, 0x00000015, 0x00000002, 0x00050051, 0x00000004, 0x00000020, 0x00000015, 0x00000003, 0x00070050, 0x00000005, 0x00000021, 0x0000001c, 0x0000001e, 0x0000001f, 0x00000020, 0x00050041, 0x00000013, 0x00000016, 0x00000010, 0x00000012, 0x0003003e, 0x00000016, 0x00000021, 0x0004003d, 0x00000005, 0x00000017, 0x00000008, 0x0003003e, 0x0000000a, 0x00000017, 0x0004003d, 0x00000005, 0x00000018, 0x00000009, 0x00050051, 0x00000004, 0x00000019, 0x00000018, 0x00000000, 0x00050051, 0x00000004, 0x0000001a, 0x00000018, 0x00000001, 0x00050050, 0x0000000b, 0x0000001b, 0x00000019, 0x0000001a, 0x0003003e, 0x0000000d, 0x0000001b, 0x000100fd, 0x00010038
};

static const uint32_t g1vk_textured_frag_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x0000003c, 0x00000000, 0x00020011, 0x00000001, 0x0003000e, 0x00000000, 0x00000001, 0x0008000f, 0x00000004, 0x00000001, 0x6e69616d, 0x00000000, 0x00000008, 0x0000000a, 0x0000000c, 0x00030010, 0x00000001, 0x00000007, 0x00040005, 0x00000001, 0x6e69616d, 0x00000000, 0x00050005, 0x00000008, 0x635f6e69, 0x726f6c6f, 0x00000000, 0x00040005, 0x0000000a, 0x755f6e69, 0x00000076, 0x00050005, 0x0000000c, 0x5f74756f, 0x6f6c6f63, 0x00000072, 0x00040005, 0x00000010, 0x65745f75, 0x00000078, 0x00040047, 0x00000008, 0x0000001e, 0x00000000, 0x00040047, 0x0000000a, 0x0000001e, 0x00000001, 0x00040047, 0x0000000c, 0x0000001e, 0x00000000, 0x00040047, 0x00000010, 0x00000021, 0x00000000, 0x00040047, 0x00000010, 0x00000022, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000004, 0x00000020, 0x00040017, 0x00000005, 0x00000004, 0x00000004, 0x00040017, 0x00000006, 0x00000004, 0x00000002, 0x00040020, 0x00000007, 0x00000001, 0x00000005, 0x0004003b, 0x00000007, 0x00000008, 0x00000001, 0x00040020, 0x00000009, 0x00000001, 0x00000006, 0x0004003b, 0x00000009, 0x0000000a, 0x00000001, 0x00040020, 0x0000000b, 0x00000003, 0x00000005, 0x0004003b, 0x0000000b, 0x0000000c, 0x00000003, 0x00090019, 0x0000000d, 0x00000004, 0x00000001, 0x00000000, 0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x0003001b, 0x0000000e, 0x0000000d, 0x00040020, 0x0000000f, 0x00000000, 0x0000000e, 0x0004003b, 0x0000000f, 0x00000010, 0x00000000, 0x00050036, 0x00000002, 0x00000001, 0x00000000, 0x00000003, 0x000200f8, 0x00000011, 0x0004003d, 0x00000005, 0x00000012, 0x00000008, 0x0004003d, 0x00000006, 0x00000013, 0x0000000a, 0x0004003d, 0x0000000e, 0x00000014, 0x00000010, 0x00050057, 0x00000005, 0x00000015, 0x00000014, 0x00000013, 0x00050085, 0x00000005, 0x00000016, 0x00000012, 0x00000015, 0x0003003e, 0x0000000c, 0x00000016, 0x000100fd, 0x00010038
};



static const uint32_t g1vk_textured_modulate_atest_frag_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x00000021, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x0008000f, 0x00000004, 0x00000001, 0x6e69616d, 0x00000000, 0x00000008,
    0x0000000a, 0x0000000c, 0x00030010, 0x00000001, 0x00000007, 0x00040047, 0x00000008, 0x0000001e,
    0x00000000, 0x00040047, 0x0000000a, 0x0000001e, 0x00000001, 0x00040047, 0x0000000c, 0x0000001e,
    0x00000000, 0x00040047, 0x00000010, 0x00000021, 0x00000000, 0x00040047, 0x00000010, 0x00000022,
    0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000004,
    0x00000020, 0x00040017, 0x00000005, 0x00000004, 0x00000004, 0x00040017, 0x00000006, 0x00000004,
    0x00000002, 0x00020014, 0x00000007, 0x00040020, 0x0000001e, 0x00000001, 0x00000005, 0x0004003b,
    0x0000001e, 0x00000008, 0x00000001, 0x00040020, 0x0000001f, 0x00000001, 0x00000006, 0x0004003b,
    0x0000001f, 0x0000000a, 0x00000001, 0x00040020, 0x00000020, 0x00000003, 0x00000005, 0x0004003b,
    0x00000020, 0x0000000c, 0x00000003, 0x00090019, 0x0000000d, 0x00000004, 0x00000001, 0x00000000,
    0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x0003001b, 0x0000000e, 0x0000000d, 0x00040020,
    0x0000000f, 0x00000000, 0x0000000e, 0x0004003b, 0x0000000f, 0x00000010, 0x00000000, 0x0004002b,
    0x00000004, 0x00000012, 0x00000000, 0x00050036, 0x00000002, 0x00000001, 0x00000000, 0x00000003,
    0x000200f8, 0x00000013, 0x0004003d, 0x00000005, 0x00000014, 0x00000008, 0x0004003d, 0x00000006,
    0x00000015, 0x0000000a, 0x0004003d, 0x0000000e, 0x00000016, 0x00000010, 0x00050057, 0x00000005,
    0x00000017, 0x00000016, 0x00000015, 0x00050085, 0x00000005, 0x00000018, 0x00000014, 0x00000017,
    0x00050051, 0x00000004, 0x00000019, 0x00000018, 0x00000003, 0x000500bc, 0x00000007, 0x0000001a,
    0x00000019, 0x00000012, 0x000300f7, 0x0000001b, 0x00000000, 0x000400fa, 0x0000001a, 0x0000001c,
    0x0000001b, 0x000200f8, 0x0000001c, 0x000100fc, 0x000200f8, 0x0000001b, 0x0003003e, 0x0000000c,
    0x00000018, 0x000100fd, 0x00010038
};

static const uint32_t g1vk_textured_replace_atest_frag_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x00000021, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x0008000f, 0x00000004, 0x00000001, 0x6e69616d, 0x00000000, 0x00000008,
    0x0000000a, 0x0000000c, 0x00030010, 0x00000001, 0x00000007, 0x00040047, 0x00000008, 0x0000001e,
    0x00000000, 0x00040047, 0x0000000a, 0x0000001e, 0x00000001, 0x00040047, 0x0000000c, 0x0000001e,
    0x00000000, 0x00040047, 0x00000010, 0x00000021, 0x00000000, 0x00040047, 0x00000010, 0x00000022,
    0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000004,
    0x00000020, 0x00040017, 0x00000005, 0x00000004, 0x00000004, 0x00040017, 0x00000006, 0x00000004,
    0x00000002, 0x00020014, 0x00000007, 0x00040020, 0x0000001e, 0x00000001, 0x00000005, 0x0004003b,
    0x0000001e, 0x00000008, 0x00000001, 0x00040020, 0x0000001f, 0x00000001, 0x00000006, 0x0004003b,
    0x0000001f, 0x0000000a, 0x00000001, 0x00040020, 0x00000020, 0x00000003, 0x00000005, 0x0004003b,
    0x00000020, 0x0000000c, 0x00000003, 0x00090019, 0x0000000d, 0x00000004, 0x00000001, 0x00000000,
    0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x0003001b, 0x0000000e, 0x0000000d, 0x00040020,
    0x0000000f, 0x00000000, 0x0000000e, 0x0004003b, 0x0000000f, 0x00000010, 0x00000000, 0x0004002b,
    0x00000004, 0x00000012, 0x00000000, 0x00050036, 0x00000002, 0x00000001, 0x00000000, 0x00000003,
    0x000200f8, 0x00000013, 0x0004003d, 0x00000005, 0x00000014, 0x00000008, 0x0004003d, 0x00000006,
    0x00000015, 0x0000000a, 0x0004003d, 0x0000000e, 0x00000016, 0x00000010, 0x00050057, 0x00000005,
    0x00000017, 0x00000016, 0x00000015, 0x00050051, 0x00000004, 0x00000019, 0x00000017, 0x00000003,
    0x000500bc, 0x00000007, 0x0000001a, 0x00000019, 0x00000012, 0x000300f7, 0x0000001b, 0x00000000,
    0x000400fa, 0x0000001a, 0x0000001c, 0x0000001b, 0x000200f8, 0x0000001c, 0x000100fc, 0x000200f8,
    0x0000001b, 0x0003003e, 0x0000000c, 0x00000017, 0x000100fd, 0x00010038
};

static const uint32_t g1vk_textured_combine_add_frag_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x00000027, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000012, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0008000f, 0x00000004, 0x00000003, 0x6e69616d, 0x00000000, 0x00000009, 0x0000000b, 0x0000000d,
    0x00030010, 0x00000003, 0x00000007, 0x00040005, 0x00000003, 0x6e69616d, 0x00000000, 0x00050005,
    0x00000009, 0x635f6e69, 0x726f6c6f, 0x00000000, 0x00040005, 0x0000000b, 0x755f6e69, 0x00000076,
    0x00050005, 0x0000000d, 0x5f74756f, 0x6f6c6f63, 0x00000072, 0x00040005, 0x00000011, 0x65745f75,
    0x00000078, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00040047, 0x0000000b, 0x0000001e,
    0x00000001, 0x00040047, 0x0000000d, 0x0000001e, 0x00000000, 0x00040047, 0x00000011, 0x00000021,
    0x00000000, 0x00040047, 0x00000011, 0x00000022, 0x00000000, 0x00020013, 0x00000001, 0x00030021,
    0x00000002, 0x00000001, 0x00030016, 0x00000004, 0x00000020, 0x00040017, 0x00000005, 0x00000004,
    0x00000002, 0x00040017, 0x00000006, 0x00000004, 0x00000003, 0x00040017, 0x00000007, 0x00000004,
    0x00000004, 0x00040020, 0x00000008, 0x00000001, 0x00000007, 0x0004003b, 0x00000008, 0x00000009,
    0x00000001, 0x00040020, 0x0000000a, 0x00000001, 0x00000005, 0x0004003b, 0x0000000a, 0x0000000b,
    0x00000001, 0x00040020, 0x0000000c, 0x00000003, 0x00000007, 0x0004003b, 0x0000000c, 0x0000000d,
    0x00000003, 0x00090019, 0x0000000e, 0x00000004, 0x00000001, 0x00000000, 0x00000000, 0x00000000,
    0x00000001, 0x00000000, 0x0003001b, 0x0000000f, 0x0000000e, 0x00040020, 0x00000010, 0x00000000,
    0x0000000f, 0x0004003b, 0x00000010, 0x00000011, 0x00000000, 0x0004002b, 0x00000004, 0x00000013,
    0x00000000, 0x0004002b, 0x00000004, 0x00000014, 0x3f800000, 0x0006002c, 0x00000006, 0x00000015,
    0x00000013, 0x00000013, 0x00000013, 0x0006002c, 0x00000006, 0x00000016, 0x00000014, 0x00000014,
    0x00000014, 0x00050036, 0x00000001, 0x00000003, 0x00000000, 0x00000002, 0x000200f8, 0x00000017,
    0x0004003d, 0x00000007, 0x00000018, 0x00000009, 0x0004003d, 0x00000005, 0x00000019, 0x0000000b,
    0x0004003d, 0x0000000f, 0x0000001a, 0x00000011, 0x00050057, 0x00000007, 0x0000001b, 0x0000001a,
    0x00000019, 0x0008004f, 0x00000006, 0x0000001c, 0x0000001b, 0x0000001b, 0x00000000, 0x00000001,
    0x00000002, 0x0008004f, 0x00000006, 0x0000001d, 0x00000018, 0x00000018, 0x00000000, 0x00000001,
    0x00000002, 0x00050081, 0x00000006, 0x0000001e, 0x0000001c, 0x0000001d, 0x0008000c, 0x00000006,
    0x0000001f, 0x00000012, 0x0000002b, 0x0000001e, 0x00000015, 0x00000016, 0x00050051, 0x00000004,
    0x00000020, 0x0000001b, 0x00000003, 0x00050051, 0x00000004, 0x00000021, 0x00000018, 0x00000003,
    0x00050085, 0x00000004, 0x00000022, 0x00000020, 0x00000021, 0x00050051, 0x00000004, 0x00000023,
    0x0000001f, 0x00000000, 0x00050051, 0x00000004, 0x00000024, 0x0000001f, 0x00000001, 0x00050051,
    0x00000004, 0x00000025, 0x0000001f, 0x00000002, 0x00070050, 0x00000007, 0x00000026, 0x00000023,
    0x00000024, 0x00000025, 0x00000022, 0x0003003e, 0x0000000d, 0x00000026, 0x000100fd, 0x00010038
};

static const uint32_t g1vk_textured_combine_add_atest_frag_spv[] = {
    0x07230203, 0x00010000, 0x00000000, 0x0000002b, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000012, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0008000f, 0x00000004, 0x00000003, 0x6e69616d, 0x00000000, 0x00000009, 0x0000000b, 0x0000000d,
    0x00030010, 0x00000003, 0x00000007, 0x00040005, 0x00000003, 0x6e69616d, 0x00000000, 0x00050005,
    0x00000009, 0x635f6e69, 0x726f6c6f, 0x00000000, 0x00040005, 0x0000000b, 0x755f6e69, 0x00000076,
    0x00050005, 0x0000000d, 0x5f74756f, 0x6f6c6f63, 0x00000072, 0x00040005, 0x00000011, 0x65745f75,
    0x00000078, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00040047, 0x0000000b, 0x0000001e,
    0x00000001, 0x00040047, 0x0000000d, 0x0000001e, 0x00000000, 0x00040047, 0x00000011, 0x00000021,
    0x00000000, 0x00040047, 0x00000011, 0x00000022, 0x00000000, 0x00020013, 0x00000001, 0x00030021,
    0x00000002, 0x00000001, 0x00030016, 0x00000004, 0x00000020, 0x00040017, 0x00000005, 0x00000004,
    0x00000002, 0x00040017, 0x00000006, 0x00000004, 0x00000003, 0x00040017, 0x00000007, 0x00000004,
    0x00000004, 0x00020014, 0x00000027, 0x00040020, 0x00000008, 0x00000001, 0x00000007, 0x0004003b,
    0x00000008, 0x00000009, 0x00000001, 0x00040020, 0x0000000a, 0x00000001, 0x00000005, 0x0004003b,
    0x0000000a, 0x0000000b, 0x00000001, 0x00040020, 0x0000000c, 0x00000003, 0x00000007, 0x0004003b,
    0x0000000c, 0x0000000d, 0x00000003, 0x00090019, 0x0000000e, 0x00000004, 0x00000001, 0x00000000,
    0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x0003001b, 0x0000000f, 0x0000000e, 0x00040020,
    0x00000010, 0x00000000, 0x0000000f, 0x0004003b, 0x00000010, 0x00000011, 0x00000000, 0x0004002b,
    0x00000004, 0x00000013, 0x00000000, 0x0004002b, 0x00000004, 0x00000014, 0x3f800000, 0x0006002c,
    0x00000006, 0x00000015, 0x00000013, 0x00000013, 0x00000013, 0x0006002c, 0x00000006, 0x00000016,
    0x00000014, 0x00000014, 0x00000014, 0x00050036, 0x00000001, 0x00000003, 0x00000000, 0x00000002,
    0x000200f8, 0x00000017, 0x0004003d, 0x00000007, 0x00000018, 0x00000009, 0x0004003d, 0x00000005,
    0x00000019, 0x0000000b, 0x0004003d, 0x0000000f, 0x0000001a, 0x00000011, 0x00050057, 0x00000007,
    0x0000001b, 0x0000001a, 0x00000019, 0x0008004f, 0x00000006, 0x0000001c, 0x0000001b, 0x0000001b,
    0x00000000, 0x00000001, 0x00000002, 0x0008004f, 0x00000006, 0x0000001d, 0x00000018, 0x00000018,
    0x00000000, 0x00000001, 0x00000002, 0x00050081, 0x00000006, 0x0000001e, 0x0000001c, 0x0000001d,
    0x0008000c, 0x00000006, 0x0000001f, 0x00000012, 0x0000002b, 0x0000001e, 0x00000015, 0x00000016,
    0x00050051, 0x00000004, 0x00000020, 0x0000001b, 0x00000003, 0x00050051, 0x00000004, 0x00000021,
    0x00000018, 0x00000003, 0x00050085, 0x00000004, 0x00000022, 0x00000020, 0x00000021, 0x000500bc,
    0x00000027, 0x00000028, 0x00000022, 0x00000013, 0x000300f7, 0x0000002a, 0x00000000, 0x000400fa,
    0x00000028, 0x00000029, 0x0000002a, 0x000200f8, 0x00000029, 0x000100fc, 0x000200f8, 0x0000002a,
    0x00050051, 0x00000004, 0x00000023, 0x0000001f, 0x00000000, 0x00050051, 0x00000004, 0x00000024,
    0x0000001f, 0x00000001, 0x00050051, 0x00000004, 0x00000025, 0x0000001f, 0x00000002, 0x00070050,
    0x00000007, 0x00000026, 0x00000023, 0x00000024, 0x00000025, 0x00000022, 0x0003003e, 0x0000000d,
    0x00000026, 0x000100fd, 0x00010038
};

static bool create_shader_module(G1VK_VkDispatch *vk, const uint32_t *code, size_t code_size, VkShaderModule *out) {
    if (!vk || !vk->CreateShaderModule || !code || !out || code_size == 0u) {
        return false;
    }
    VkShaderModuleCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = code_size;
    ci.pCode = code;
    VkResult r = vk->CreateShaderModule(vk->device, &ci, NULL, out);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateShaderModule", r);
        *out = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static bool simple_draw_topology(GLenum mode, VkPrimitiveTopology *out) {
    if (!out) {
        return false;
    }
    switch (mode) {
        case GL_POINTS:
            *out = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
            return true;
        case GL_LINES:
            *out = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
            return true;
        case GL_TRIANGLES:
            *out = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            return true;
        default:
            return false;
    }
}

static bool simple_blend_factor(GLenum f, uint32_t *out) {
    if (!out) {
        return false;
    }
    switch (f) {
        case GL_ZERO: *out = VK_BLEND_FACTOR_ZERO; return true;
        case GL_ONE: *out = VK_BLEND_FACTOR_ONE; return true;
        case GL_SRC_COLOR: *out = VK_BLEND_FACTOR_SRC_COLOR; return true;
        case GL_ONE_MINUS_SRC_COLOR: *out = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR; return true;
        case GL_DST_COLOR: *out = VK_BLEND_FACTOR_DST_COLOR; return true;
        case GL_ONE_MINUS_DST_COLOR: *out = VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR; return true;
        case GL_SRC_ALPHA: *out = VK_BLEND_FACTOR_SRC_ALPHA; return true;
        case GL_ONE_MINUS_SRC_ALPHA: *out = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; return true;
        case GL_DST_ALPHA: *out = VK_BLEND_FACTOR_DST_ALPHA; return true;
        case GL_ONE_MINUS_DST_ALPHA: *out = VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA; return true;
        case GL_SRC_ALPHA_SATURATE: *out = VK_BLEND_FACTOR_SRC_ALPHA_SATURATE; return true;
        default: return false;
    }
}

static VkFlags simple_color_write_mask(const G1VK_Context *ctx) {
    VkFlags mask = 0u;
    if (ctx->color_mask[0]) { mask |= VK_COLOR_COMPONENT_R_BIT; }
    if (ctx->color_mask[1]) { mask |= VK_COLOR_COMPONENT_G_BIT; }
    if (ctx->color_mask[2]) { mask |= VK_COLOR_COMPONENT_B_BIT; }
    if (ctx->color_mask[3]) { mask |= VK_COLOR_COMPONENT_A_BIT; }
    return mask;
}

static bool pipeline_color_mask_equal(const GLboolean a[4], const GLboolean b[4]) {
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (a[i] != b[i]) { return false; }
    }
    return true;
}

static bool pipeline_cache_entry_matches(const G1VK_Context *ctx,
                                         const G1VK_VkWindowSurface *surface,
                                         const G1VK_VkPipelineCacheEntry *e,
                                         bool textured,
                                         VkPrimitiveTopology topology,
                                         bool blend_enable,
                                         G1VK_FastTexEnvOp env_op) {
    if (!ctx || !surface || !e || !e->valid || !e->pipeline || !e->layout) { return false; }
    if (e->textured != textured || e->format != surface->image_format || e->topology != topology ||
        e->blend_enable != blend_enable) { return false; }
    if (textured && e->env_op != env_op) { return false; }
    if (blend_enable && (e->blend_src != ctx->blend_src || e->blend_dst != ctx->blend_dst)) { return false; }
    return pipeline_color_mask_equal(e->color_mask, ctx->color_mask);
}

static void pipeline_cache_select(G1VK_VkWindowSurface *surface, G1VK_VkPipelineCacheEntry *e) {
    if (!surface || !e || !e->valid) { return; }
    if (e->textured) {
        surface->textured_pipeline = e->pipeline;
        surface->textured_pipeline_layout = e->layout;
        surface->textured_pipeline_format = e->format;
        surface->textured_pipeline_topology = e->topology;
        surface->textured_pipeline_blend_enable = e->blend_enable;
        surface->textured_pipeline_blend_src = e->blend_src;
        surface->textured_pipeline_blend_dst = e->blend_dst;
        for (uint32_t i = 0u; i < 4u; ++i) { surface->textured_pipeline_color_mask[i] = e->color_mask[i]; }
        surface->textured_pipeline_env_op = e->env_op;
    } else {
        surface->simple_pipeline = e->pipeline;
        surface->simple_pipeline_layout = e->layout;
        surface->simple_pipeline_format = e->format;
        surface->simple_pipeline_topology = e->topology;
        surface->simple_pipeline_blend_enable = e->blend_enable;
        surface->simple_pipeline_blend_src = e->blend_src;
        surface->simple_pipeline_blend_dst = e->blend_dst;
        for (uint32_t i = 0u; i < 4u; ++i) { surface->simple_pipeline_color_mask[i] = e->color_mask[i]; }
    }
}

static G1VK_VkPipelineCacheEntry *pipeline_cache_find(G1VK_VkWindowSurface *surface,
                                                      const G1VK_Context *ctx,
                                                      bool textured,
                                                      VkPrimitiveTopology topology,
                                                      bool blend_enable,
                                                      G1VK_FastTexEnvOp env_op) {
    if (!surface || !ctx) { return NULL; }
    for (uint32_t i = 0u; i < G1VK_PIPELINE_CACHE_SIZE; ++i) {
        G1VK_VkPipelineCacheEntry *e = &surface->pipeline_cache[i];
        if (pipeline_cache_entry_matches(ctx, surface, e, textured, topology, blend_enable, env_op)) {
            e->last_used = ++surface->pipeline_cache_clock;
            pipeline_cache_select(surface, e);
            return e;
        }
    }
    return NULL;
}

static void pipeline_cache_destroy_entry(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, G1VK_VkPipelineCacheEntry *e) {
    if (!ctx || !surface || !e || !e->valid) { return; }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (vk->device && e->pipeline && vk->DestroyPipeline) { vk->DestroyPipeline(vk->device, e->pipeline, NULL); }
    if (vk->device && e->layout && vk->DestroyPipelineLayout) { vk->DestroyPipelineLayout(vk->device, e->layout, NULL); }
    if (surface->simple_pipeline == e->pipeline) { surface->simple_pipeline = VK_NULL_HANDLE; surface->simple_pipeline_layout = VK_NULL_HANDLE; }
    if (surface->textured_pipeline == e->pipeline) { surface->textured_pipeline = VK_NULL_HANDLE; surface->textured_pipeline_layout = VK_NULL_HANDLE; }
    memset(e, 0, sizeof(*e));
}

static void pipeline_cache_destroy_all(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface) { return; }
    for (uint32_t i = 0u; i < G1VK_PIPELINE_CACHE_SIZE; ++i) {
        pipeline_cache_destroy_entry(ctx, surface, &surface->pipeline_cache[i]);
    }
    surface->simple_pipeline = VK_NULL_HANDLE;
    surface->simple_pipeline_layout = VK_NULL_HANDLE;
    surface->textured_pipeline = VK_NULL_HANDLE;
    surface->textured_pipeline_layout = VK_NULL_HANDLE;
}

static G1VK_VkPipelineCacheEntry *pipeline_cache_alloc(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface) { return NULL; }
    G1VK_VkPipelineCacheEntry *victim = NULL;
    for (uint32_t i = 0u; i < G1VK_PIPELINE_CACHE_SIZE; ++i) {
        if (!surface->pipeline_cache[i].valid) { return &surface->pipeline_cache[i]; }
        if (!victim || surface->pipeline_cache[i].last_used < victim->last_used) { victim = &surface->pipeline_cache[i]; }
    }
    if (victim) { pipeline_cache_destroy_entry(ctx, surface, victim); }
    return victim;
}

static void pipeline_cache_adopt_current(G1VK_Context *ctx,
                                         G1VK_VkWindowSurface *surface,
                                         bool textured,
                                         G1VK_FastTexEnvOp env_op) {
    G1VK_VkPipelineCacheEntry *e = pipeline_cache_alloc(ctx, surface);
    if (!e) { return; }
    memset(e, 0, sizeof(*e));
    e->valid = true;
    e->textured = textured;
    if (textured) {
        e->pipeline = surface->textured_pipeline;
        e->layout = surface->textured_pipeline_layout;
        e->format = surface->textured_pipeline_format;
        e->topology = surface->textured_pipeline_topology;
        e->blend_enable = surface->textured_pipeline_blend_enable;
        e->blend_src = surface->textured_pipeline_blend_src;
        e->blend_dst = surface->textured_pipeline_blend_dst;
        e->env_op = env_op;
        for (uint32_t i = 0u; i < 4u; ++i) { e->color_mask[i] = surface->textured_pipeline_color_mask[i]; }
    } else {
        e->pipeline = surface->simple_pipeline;
        e->layout = surface->simple_pipeline_layout;
        e->format = surface->simple_pipeline_format;
        e->topology = surface->simple_pipeline_topology;
        e->blend_enable = surface->simple_pipeline_blend_enable;
        e->blend_src = surface->simple_pipeline_blend_src;
        e->blend_dst = surface->simple_pipeline_blend_dst;
        for (uint32_t i = 0u; i < 4u; ++i) { e->color_mask[i] = surface->simple_pipeline_color_mask[i]; }
    }
    e->last_used = ++surface->pipeline_cache_clock;
}

static bool simple_pipeline_key_matches(const G1VK_Context *ctx, const G1VK_VkWindowSurface *surface, VkPrimitiveTopology topology, bool blend_enable) {
    if (!surface->simple_pipeline || !surface->simple_pipeline_layout || surface->simple_pipeline_format != surface->image_format) {
        return false;
    }
    if (surface->simple_pipeline_topology != topology || surface->simple_pipeline_blend_enable != blend_enable) {
        return false;
    }
    if (blend_enable && (surface->simple_pipeline_blend_src != ctx->blend_src || surface->simple_pipeline_blend_dst != ctx->blend_dst)) {
        return false;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (surface->simple_pipeline_color_mask[i] != ctx->color_mask[i]) {
            return false;
        }
    }
    return true;
}

static bool ensure_simple_pipeline_uncached(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface || !surface->render_pass) {
        return false;
    }
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (!simple_draw_topology(ctx->last_draw.lowered_mode, &topology)) {
        return false;
    }
    bool blend_enable = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    uint32_t src_blend = VK_BLEND_FACTOR_ONE;
    uint32_t dst_blend = VK_BLEND_FACTOR_ZERO;
    if (blend_enable && (!simple_blend_factor(ctx->blend_src, &src_blend) || !simple_blend_factor(ctx->blend_dst, &dst_blend))) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (simple_pipeline_key_matches(ctx, surface, topology, blend_enable)) {
        return true;
    }
    if (surface->simple_pipeline && vk->DestroyPipeline) {
        vk->DestroyPipeline(vk->device, surface->simple_pipeline, NULL);
    }
    if (surface->simple_pipeline_layout && vk->DestroyPipelineLayout) {
        vk->DestroyPipelineLayout(vk->device, surface->simple_pipeline_layout, NULL);
    }
    surface->simple_pipeline = VK_NULL_HANDLE;
    surface->simple_pipeline_layout = VK_NULL_HANDLE;
    surface->simple_pipeline_format = VK_FORMAT_UNDEFINED;
    surface->simple_pipeline_topology = topology;
    surface->simple_pipeline_blend_enable = blend_enable;
    surface->simple_pipeline_blend_src = ctx->blend_src;
    surface->simple_pipeline_blend_dst = ctx->blend_dst;
    for (uint32_t i = 0u; i < 4u; ++i) {
        surface->simple_pipeline_color_mask[i] = ctx->color_mask[i];
    }

    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule fragm = VK_NULL_HANDLE;
    if (!create_shader_module(vk, g1vk_simple_vert_spv, sizeof(g1vk_simple_vert_spv), &vert) ||
        !create_shader_module(vk, g1vk_simple_frag_spv, sizeof(g1vk_simple_frag_spv), &fragm)) {
        if (vert) { vk->DestroyShaderModule(vk->device, vert, NULL); }
        if (fragm) { vk->DestroyShaderModule(vk->device, fragm, NULL); }
        return false;
    }

    VkPipelineLayoutCreateInfo plci;
    memset(&plci, 0, sizeof(plci));
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    VkResult r = vk->CreatePipelineLayout(vk->device, &plci, NULL, &surface->simple_pipeline_layout);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreatePipelineLayout(simple)", r);
        vk->DestroyShaderModule(vk->device, vert, NULL);
        vk->DestroyShaderModule(vk->device, fragm, NULL);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragm;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding;
    memset(&binding, 0, sizeof(binding));
    binding.binding = 0u;
    binding.stride = (uint32_t)sizeof(G1VK_StageVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attrs[2];
    memset(attrs, 0, sizeof(attrs));
    attrs[0].location = 0u;
    attrs[0].binding = 0u;
    attrs[0].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attrs[0].offset = (uint32_t)offsetof(G1VK_StageVertex, position);
    attrs[1].location = 1u;
    attrs[1].binding = 0u;
    attrs[1].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attrs[1].offset = (uint32_t)offsetof(G1VK_StageVertex, color);

    VkPipelineVertexInputStateCreateInfo vis;
    memset(&vis, 0, sizeof(vis));
    vis.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vis.vertexBindingDescriptionCount = 1u;
    vis.pVertexBindingDescriptions = &binding;
    vis.vertexAttributeDescriptionCount = 2u;
    vis.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo ia;
    memset(&ia, 0, sizeof(ia));
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = topology;

    VkPipelineViewportStateCreateInfo vp;
    memset(&vp, 0, sizeof(vp));
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1u;
    vp.scissorCount = 1u;

    VkPipelineRasterizationStateCreateInfo rs;
    memset(&rs, 0, sizeof(rs));
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms;
    memset(&ms, 0, sizeof(ms));
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cba;
    memset(&cba, 0, sizeof(cba));
    cba.blendEnable = blend_enable ? VK_TRUE : VK_FALSE;
    cba.srcColorBlendFactor = blend_enable ? src_blend : VK_BLEND_FACTOR_ONE;
    cba.dstColorBlendFactor = blend_enable ? dst_blend : VK_BLEND_FACTOR_ZERO;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = blend_enable ? src_blend : VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = blend_enable ? dst_blend : VK_BLEND_FACTOR_ZERO;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = simple_color_write_mask(ctx);

    VkPipelineColorBlendStateCreateInfo cb;
    memset(&cb, 0, sizeof(cb));
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.logicOp = VK_LOGIC_OP_COPY;
    cb.attachmentCount = 1u;
    cb.pAttachments = &cba;

    VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn;
    memset(&dyn, 0, sizeof(dyn));
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2u;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gpci;
    memset(&gpci, 0, sizeof(gpci));
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2u;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vis;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = surface->simple_pipeline_layout;
    gpci.renderPass = surface->render_pass;
    gpci.subpass = 0u;

    r = vk->CreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1u, &gpci, NULL, &surface->simple_pipeline);
    vk->DestroyShaderModule(vk->device, vert, NULL);
    vk->DestroyShaderModule(vk->device, fragm, NULL);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateGraphicsPipelines(simple)", r);
        vk->DestroyPipelineLayout(vk->device, surface->simple_pipeline_layout, NULL);
        surface->simple_pipeline_layout = VK_NULL_HANDLE;
        surface->simple_pipeline = VK_NULL_HANDLE;
        surface->simple_pipeline_format = VK_FORMAT_UNDEFINED;
        return false;
    }
    surface->simple_pipeline_format = surface->image_format;
    return true;
}

static bool ensure_simple_pipeline(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface || !surface->render_pass) { return false; }
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (!simple_draw_topology(ctx->last_draw.lowered_mode, &topology)) { return false; }
    bool blend_enable = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    uint32_t src_blend = VK_BLEND_FACTOR_ONE, dst_blend = VK_BLEND_FACTOR_ZERO;
    if (blend_enable && (!simple_blend_factor(ctx->blend_src, &src_blend) || !simple_blend_factor(ctx->blend_dst, &dst_blend))) { return false; }
    if (pipeline_cache_find(surface, ctx, false, topology, blend_enable, G1VK_FAST_TEXENV_MODULATE)) { return true; }
    surface->simple_pipeline = VK_NULL_HANDLE;
    surface->simple_pipeline_layout = VK_NULL_HANDLE;
    surface->simple_pipeline_format = VK_FORMAT_UNDEFINED;
    if (!ensure_simple_pipeline_uncached(ctx, surface)) { return false; }
    pipeline_cache_adopt_current(ctx, surface, false, G1VK_FAST_TEXENV_MODULATE);
    return true;
}


static bool textured_pipeline_key_matches(const G1VK_Context *ctx, const G1VK_VkWindowSurface *surface, VkPrimitiveTopology topology, bool blend_enable, G1VK_FastTexEnvOp env_op) {
    if (!surface->textured_pipeline || !surface->textured_pipeline_layout || surface->textured_pipeline_format != surface->image_format) {
        return false;
    }
    if (surface->textured_pipeline_topology != topology ||
        surface->textured_pipeline_blend_enable != blend_enable ||
        surface->textured_pipeline_env_op != env_op) {
        return false;
    }
    if (blend_enable && (surface->textured_pipeline_blend_src != ctx->blend_src || surface->textured_pipeline_blend_dst != ctx->blend_dst)) {
        return false;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (surface->textured_pipeline_color_mask[i] != ctx->color_mask[i]) {
            return false;
        }
    }
    return true;
}

static bool ensure_textured_pipeline_uncached(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, G1VK_FastTexEnvOp env_op) {
    if (!ctx || !surface || !surface->render_pass || !ctx->texture_set_layout) {
        return false;
    }
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (!simple_draw_topology(ctx->last_draw.lowered_mode, &topology)) {
        return false;
    }
    bool blend_enable = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    uint32_t src_blend = VK_BLEND_FACTOR_ONE;
    uint32_t dst_blend = VK_BLEND_FACTOR_ZERO;
    if (blend_enable && (!simple_blend_factor(ctx->blend_src, &src_blend) || !simple_blend_factor(ctx->blend_dst, &dst_blend))) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (textured_pipeline_key_matches(ctx, surface, topology, blend_enable, env_op)) {
        return true;
    }
    if (surface->textured_pipeline && vk->DestroyPipeline) { vk->DestroyPipeline(vk->device, surface->textured_pipeline, NULL); }
    if (surface->textured_pipeline_layout && vk->DestroyPipelineLayout) { vk->DestroyPipelineLayout(vk->device, surface->textured_pipeline_layout, NULL); }
    surface->textured_pipeline = VK_NULL_HANDLE;
    surface->textured_pipeline_layout = VK_NULL_HANDLE;
    surface->textured_pipeline_format = VK_FORMAT_UNDEFINED;
    surface->textured_pipeline_topology = topology;
    surface->textured_pipeline_blend_enable = blend_enable;
    surface->textured_pipeline_blend_src = ctx->blend_src;
    surface->textured_pipeline_blend_dst = ctx->blend_dst;
    surface->textured_pipeline_env_op = env_op;
    for (uint32_t i = 0u; i < 4u; ++i) { surface->textured_pipeline_color_mask[i] = ctx->color_mask[i]; }

    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule fragm = VK_NULL_HANDLE;
    const uint32_t *frag_spv = g1vk_textured_frag_spv;
    size_t frag_spv_size = sizeof(g1vk_textured_frag_spv);
    if (env_op == G1VK_FAST_TEXENV_REPLACE_ATEST_GT0) {
        frag_spv = g1vk_textured_replace_atest_frag_spv;
        frag_spv_size = sizeof(g1vk_textured_replace_atest_frag_spv);
    } else if (env_op == G1VK_FAST_TEXENV_MODULATE_ATEST_GT0 ||
               env_op == G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE_ATEST_GT0 ||
               env_op == G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE_ATEST_GT0 ||
               env_op == G1VK_FAST_TEXENV_DECAL_OPAQUE_ATEST_GT0) {
        frag_spv = g1vk_textured_modulate_atest_frag_spv;
        frag_spv_size = sizeof(g1vk_textured_modulate_atest_frag_spv);
    } else if (env_op == G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE ||
               env_op == G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE) {
        frag_spv = g1vk_textured_combine_add_frag_spv;
        frag_spv_size = sizeof(g1vk_textured_combine_add_frag_spv);
    } else if (env_op == G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE_ATEST_GT0 ||
               env_op == G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE_ATEST_GT0) {
        frag_spv = g1vk_textured_combine_add_atest_frag_spv;
        frag_spv_size = sizeof(g1vk_textured_combine_add_atest_frag_spv);
    }
    if (!create_shader_module(vk, g1vk_textured_vert_spv, sizeof(g1vk_textured_vert_spv), &vert) ||
        !create_shader_module(vk, frag_spv, frag_spv_size, &fragm)) {
        if (vert) { vk->DestroyShaderModule(vk->device, vert, NULL); }
        if (fragm) { vk->DestroyShaderModule(vk->device, fragm, NULL); }
        return false;
    }

    VkPipelineLayoutCreateInfo plci;
    memset(&plci, 0, sizeof(plci));
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1u;
    plci.pSetLayouts = &ctx->texture_set_layout;
    VkResult r = vk->CreatePipelineLayout(vk->device, &plci, NULL, &surface->textured_pipeline_layout);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreatePipelineLayout(textured)", r);
        vk->DestroyShaderModule(vk->device, vert, NULL);
        vk->DestroyShaderModule(vk->device, fragm, NULL);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragm;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding;
    memset(&binding, 0, sizeof(binding));
    binding.binding = 0u;
    binding.stride = (uint32_t)sizeof(G1VK_StageVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attrs[3];
    memset(attrs, 0, sizeof(attrs));
    attrs[0].location = 0u; attrs[0].binding = 0u; attrs[0].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[0].offset = (uint32_t)offsetof(G1VK_StageVertex, position);
    attrs[1].location = 1u; attrs[1].binding = 0u; attrs[1].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[1].offset = (uint32_t)offsetof(G1VK_StageVertex, color);
    attrs[2].location = 2u; attrs[2].binding = 0u; attrs[2].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[2].offset = (uint32_t)offsetof(G1VK_StageVertex, texcoord[0]);

    VkPipelineVertexInputStateCreateInfo vis;
    memset(&vis, 0, sizeof(vis));
    vis.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vis.vertexBindingDescriptionCount = 1u;
    vis.pVertexBindingDescriptions = &binding;
    vis.vertexAttributeDescriptionCount = 3u;
    vis.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo ia;
    memset(&ia, 0, sizeof(ia));
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = topology;

    VkPipelineViewportStateCreateInfo vp;
    memset(&vp, 0, sizeof(vp));
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1u;
    vp.scissorCount = 1u;

    VkPipelineRasterizationStateCreateInfo rs;
    memset(&rs, 0, sizeof(rs));
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms;
    memset(&ms, 0, sizeof(ms));
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cba;
    memset(&cba, 0, sizeof(cba));
    cba.blendEnable = blend_enable ? VK_TRUE : VK_FALSE;
    cba.srcColorBlendFactor = blend_enable ? src_blend : VK_BLEND_FACTOR_ONE;
    cba.dstColorBlendFactor = blend_enable ? dst_blend : VK_BLEND_FACTOR_ZERO;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = blend_enable ? src_blend : VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = blend_enable ? dst_blend : VK_BLEND_FACTOR_ZERO;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = simple_color_write_mask(ctx);

    VkPipelineColorBlendStateCreateInfo cb;
    memset(&cb, 0, sizeof(cb));
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.logicOp = VK_LOGIC_OP_COPY;
    cb.attachmentCount = 1u;
    cb.pAttachments = &cba;

    VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn;
    memset(&dyn, 0, sizeof(dyn));
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2u;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gpci;
    memset(&gpci, 0, sizeof(gpci));
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2u;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vis;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = surface->textured_pipeline_layout;
    gpci.renderPass = surface->render_pass;
    gpci.subpass = 0u;

    r = vk->CreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1u, &gpci, NULL, &surface->textured_pipeline);
    vk->DestroyShaderModule(vk->device, vert, NULL);
    vk->DestroyShaderModule(vk->device, fragm, NULL);
    if (r != VK_SUCCESS) {
        log_vk_failure("vkCreateGraphicsPipelines(textured)", r);
        vk->DestroyPipelineLayout(vk->device, surface->textured_pipeline_layout, NULL);
        surface->textured_pipeline_layout = VK_NULL_HANDLE;
        surface->textured_pipeline = VK_NULL_HANDLE;
        return false;
    }
    surface->textured_pipeline_format = surface->image_format;
    return true;
}

static bool ensure_textured_pipeline(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, G1VK_FastTexEnvOp env_op) {
    if (!ctx || !surface || !surface->render_pass || !ctx->texture_set_layout) { return false; }
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (!simple_draw_topology(ctx->last_draw.lowered_mode, &topology)) { return false; }
    bool blend_enable = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    uint32_t src_blend = VK_BLEND_FACTOR_ONE, dst_blend = VK_BLEND_FACTOR_ZERO;
    if (blend_enable && (!simple_blend_factor(ctx->blend_src, &src_blend) || !simple_blend_factor(ctx->blend_dst, &dst_blend))) { return false; }
    if (pipeline_cache_find(surface, ctx, true, topology, blend_enable, env_op)) { return true; }
    surface->textured_pipeline = VK_NULL_HANDLE;
    surface->textured_pipeline_layout = VK_NULL_HANDLE;
    surface->textured_pipeline_format = VK_FORMAT_UNDEFINED;
    if (!ensure_textured_pipeline_uncached(ctx, surface, env_op)) { return false; }
    pipeline_cache_adopt_current(ctx, surface, true, env_op);
    return true;
}


static int32_t i32_max(int32_t a, int32_t b) { return a > b ? a : b; }
static int32_t i32_min(int32_t a, int32_t b) { return a < b ? a : b; }

static void queued_draw_logical_size(const G1VK_Context *ctx, const G1VK_VkWindowSurface *surface,
                                     uint32_t *out_w, uint32_t *out_h) {
    uint32_t logical_w = 0u;
    uint32_t logical_h = 0u;
    if (ctx && ctx->default_draw_framebuffer) {
        logical_w = ctx->default_draw_framebuffer->width;
        logical_h = ctx->default_draw_framebuffer->height;
    }
    if (logical_w == 0u || logical_h == 0u) {
        logical_w = surface ? surface->extent.width : 320u;
        logical_h = surface ? surface->extent.height : 240u;
    }
    if (out_w) { *out_w = logical_w; }
    if (out_h) { *out_h = logical_h; }
}

static void map_gles_rect_to_present_rect(const G1VK_Context *ctx, const G1VK_VkWindowSurface *surface,
                                          int32_t x, int32_t y, int32_t w, int32_t h,
                                          int32_t *out_x, int32_t *out_y, int32_t *out_w, int32_t *out_h) {
    uint32_t logical_w = 0u, logical_h = 0u;
    queued_draw_logical_size(ctx, surface, &logical_w, &logical_h);
    uint32_t dest_x = 0u, dest_y = 0u, dest_w = surface ? surface->extent.width : logical_w, dest_h = surface ? surface->extent.height : logical_h;
    compute_present_dest_rect(logical_w, logical_h,
                              surface ? surface->extent.width : logical_w,
                              surface ? surface->extent.height : logical_h,
                              &dest_x, &dest_y, &dest_w, &dest_h);

    double sx = logical_w ? (double)dest_w / (double)logical_w : 1.0;
    double sy = logical_h ? (double)dest_h / (double)logical_h : 1.0;
    int32_t x0 = (int32_t)((double)dest_x + (double)x * sx);
    int32_t y0 = (int32_t)((double)dest_y + (double)y * sy);
    int32_t x1 = (int32_t)((double)dest_x + (double)(x + w) * sx + 0.999999);
    int32_t y1 = (int32_t)((double)dest_y + (double)(y + h) * sy + 0.999999);
    if (x1 < x0) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { int32_t t = y0; y0 = y1; y1 = t; }
    if (surface) {
        if (x0 < 0) { x0 = 0; }
        if (y0 < 0) { y0 = 0; }
        if (x1 > (int32_t)surface->extent.width) { x1 = (int32_t)surface->extent.width; }
        if (y1 > (int32_t)surface->extent.height) { y1 = (int32_t)surface->extent.height; }
    }
    if (x1 < x0) { x1 = x0; }
    if (y1 < y0) { y1 = y0; }
    if (out_x) { *out_x = x0; }
    if (out_y) { *out_y = y0; }
    if (out_w) { *out_w = x1 - x0; }
    if (out_h) { *out_h = y1 - y0; }
}

static VkRect2D compute_vk_scissor_from_viewport_and_gles_scissor(const G1VK_VkWindowSurface *surface,
                                                                  const G1VK_Context *ctx,
                                                                  const GLint viewport_in[4],
                                                                  bool scissor_enable,
                                                                  const GLint scissor_in[4]) {
    GLint vx = viewport_in[0];
    GLint vy = viewport_in[1];
    GLint vw = viewport_in[2];
    GLint vh = viewport_in[3];
    if (vw <= 0 || vh <= 0) {
        uint32_t logical_w = 0u, logical_h = 0u;
        queued_draw_logical_size(ctx, surface, &logical_w, &logical_h);
        vx = 0;
        vy = 0;
        vw = (GLint)logical_w;
        vh = (GLint)logical_h;
    }
    int32_t mapped_x = 0, mapped_y = 0, mapped_w = 0, mapped_h = 0;
    map_gles_rect_to_present_rect(ctx, surface, vx, vy, vw, vh, &mapped_x, &mapped_y, &mapped_w, &mapped_h);
    int32_t x0 = mapped_x;
    int32_t y0 = mapped_y;
    int32_t x1 = mapped_x + mapped_w;
    int32_t y1 = mapped_y + mapped_h;
    if (scissor_enable) {
        int32_t sx = 0, sy = 0, sw = 0, sh = 0;
        map_gles_rect_to_present_rect(ctx, surface, scissor_in[0], scissor_in[1], scissor_in[2], scissor_in[3], &sx, &sy, &sw, &sh);
        int32_t sx0 = sx;
        int32_t sy0 = sy;
        int32_t sx1 = sx + sw;
        int32_t sy1 = sy + sh;
        x0 = i32_max(x0, sx0);
        y0 = i32_max(y0, sy0);
        x1 = i32_min(x1, sx1);
        y1 = i32_min(y1, sy1);
    }
    if (x0 < 0) { x0 = 0; }
    if (y0 < 0) { y0 = 0; }
    if (x1 < x0) { x1 = x0; }
    if (y1 < y0) { y1 = y0; }
    VkRect2D out;
    memset(&out, 0, sizeof(out));
    out.offset.x = x0;
    out.offset.y = (int32_t)surface->extent.height - y1;
    out.extent.width = (uint32_t)(x1 - x0);
    out.extent.height = (uint32_t)(y1 - y0);
    return out;
}

static bool submit_simple_draw_and_present_ready(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index) {
    G1VK_VkDispatch *vk = &ctx->vk;
    bool textured = ctx->texture_units[0].texture_2d_enabled;
    G1VK_Texture *bound_tex = textured ? g1vk_texture_lookup_bound_2d(ctx, ctx->texture_units[0].bound_texture_2d) : NULL;
    if (textured) {
        if (!bound_tex || !g1vk_vk_texture_ensure(ctx, bound_tex)) {
            return false;
        }
    }
    if (!surface || image_index >= surface->image_count || !surface->framebuffers || !surface->framebuffers[image_index] ||
        !ctx->transient_vertices.buffer || !ctx->transient_indices.buffer || ctx->last_draw.index_count == 0u ||
        !(textured ? ensure_textured_pipeline(ctx, surface, G1VK_FAST_TEXENV_MODULATE) : ensure_simple_pipeline(ctx, surface))) {
        return false;
    }

    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(simple-draw)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(simple-draw)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(simple-draw)", r); return false; }

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(simple-draw)", r); return false; }

    VkClearValue clear;
    memset(&clear, 0, sizeof(clear));
    const GLfloat *cc = surface->direct_render_clear_valid ? surface->direct_render_clear_color : NULL;
    clear.color.float32[0] = cc ? cc[0] : 0.0f;
    clear.color.float32[1] = cc ? cc[1] : 0.0f;
    clear.color.float32[2] = cc ? cc[2] : 0.0f;
    clear.color.float32[3] = cc ? cc[3] : 1.0f;

    VkRenderPassBeginInfo rpbi;
    memset(&rpbi, 0, sizeof(rpbi));
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = surface->render_pass;
    rpbi.framebuffer = surface->framebuffers[image_index];
    rpbi.renderArea.offset.x = 0;
    rpbi.renderArea.offset.y = 0;
    rpbi.renderArea.extent = surface->extent;
    rpbi.clearValueCount = 1u;
    rpbi.pClearValues = &clear;
    vk->CmdBeginRenderPass(vk->command_buffer, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport;
    memset(&viewport, 0, sizeof(viewport));
    GLint vx = ctx->viewport[0];
    GLint vy = ctx->viewport[1];
    GLint vw = ctx->viewport[2];
    GLint vh = ctx->viewport[3];
    if (vw <= 0 || vh <= 0) {
        vx = 0;
        vy = 0;
        vw = (GLint)surface->extent.width;
        vh = (GLint)surface->extent.height;
    }
    viewport.x = (float)vx;
    viewport.y = (float)((GLint)surface->extent.height - (vy + vh));
    viewport.width = (float)vw;
    viewport.height = (float)vh;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    VkRect2D scissor;
    memset(&scissor, 0, sizeof(scissor));
    scissor.offset.x = vx < 0 ? 0 : vx;
    scissor.offset.y = (vy + vh > (GLint)surface->extent.height) ? 0 : (int32_t)((GLint)surface->extent.height - (vy + vh));
    scissor.extent.width = (uint32_t)((vw < 0) ? 0 : vw);
    scissor.extent.height = (uint32_t)((vh < 0) ? 0 : vh);
    if (scissor.offset.x + (int32_t)scissor.extent.width > (int32_t)surface->extent.width) {
        scissor.extent.width = surface->extent.width > (uint32_t)scissor.offset.x ? surface->extent.width - (uint32_t)scissor.offset.x : 0u;
    }
    if (scissor.offset.y + (int32_t)scissor.extent.height > (int32_t)surface->extent.height) {
        scissor.extent.height = surface->extent.height > (uint32_t)scissor.offset.y ? surface->extent.height - (uint32_t)scissor.offset.y : 0u;
    }
    vk->CmdSetViewport(vk->command_buffer, 0u, 1u, &viewport);
    vk->CmdSetScissor(vk->command_buffer, 0u, 1u, &scissor);
    if (textured) {
        vk->CmdBindPipeline(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->textured_pipeline);
        VkDescriptorSet ds = bound_tex->gpu.descriptor_set;
        vk->CmdBindDescriptorSets(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->textured_pipeline_layout, 0u, 1u, &ds, 0u, NULL);
    } else {
        vk->CmdBindPipeline(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->simple_pipeline);
    }
    VkBuffer vbuf = ctx->transient_vertices.buffer;
    VkDeviceSize offset = 0u;
    vk->CmdBindVertexBuffers(vk->command_buffer, 0u, 1u, &vbuf, &offset);
    vk->CmdBindIndexBuffer(vk->command_buffer, ctx->transient_indices.buffer, 0u, VK_INDEX_TYPE_UINT32);
    vk->CmdDrawIndexed(vk->command_buffer, ctx->last_draw.index_count, 1u, 0u, 0, 0u);
    vk->CmdEndRenderPass(vk->command_buffer);

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(simple-draw)", r); return false; }

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(simple-draw)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(simple-draw submit)", r); return false; }
    }
    if (surface->image_layouts && image_index < surface->image_count) {
        surface->image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return true;
}


static void save_pipeline_state(const G1VK_Context *ctx, G1VK_StagedDraw *draw, GLbitfield *caps, GLenum *blend_src, GLenum *blend_dst, GLboolean mask[4], GLint viewport[4]) {
    if (draw) { *draw = ctx->last_draw; }
    if (caps) { *caps = ctx->enabled_caps; }
    if (blend_src) { *blend_src = ctx->blend_src; }
    if (blend_dst) { *blend_dst = ctx->blend_dst; }
    if (mask) { for (uint32_t i = 0u; i < 4u; ++i) { mask[i] = ctx->color_mask[i]; } }
    if (viewport) { for (uint32_t i = 0u; i < 4u; ++i) { viewport[i] = ctx->viewport[i]; } }
}

static void restore_pipeline_state(G1VK_Context *ctx, const G1VK_StagedDraw *draw, GLbitfield caps, GLenum blend_src, GLenum blend_dst, const GLboolean mask[4], const GLint viewport[4]) {
    if (draw) { ctx->last_draw = *draw; }
    ctx->enabled_caps = caps;
    ctx->blend_src = blend_src;
    ctx->blend_dst = blend_dst;
    for (uint32_t i = 0u; i < 4u; ++i) { ctx->color_mask[i] = mask[i]; }
    for (uint32_t i = 0u; i < 4u; ++i) { ctx->viewport[i] = viewport[i]; }
}

static void apply_queued_draw_state(G1VK_Context *ctx, const G1VK_VkQueuedDraw *cmd) {
    ctx->last_draw.lowered_mode = cmd->lowered_mode;
    if (cmd->blend_enable) { ctx->enabled_caps |= G1VK_CAP_BLEND; }
    else { ctx->enabled_caps &= ~G1VK_CAP_BLEND; }
    ctx->blend_src = cmd->blend_src;
    ctx->blend_dst = cmd->blend_dst;
    for (uint32_t i = 0u; i < 4u; ++i) { ctx->color_mask[i] = cmd->color_mask[i]; }
    for (uint32_t i = 0u; i < 4u; ++i) { ctx->viewport[i] = cmd->viewport[i]; }
}

typedef struct G1VK_PendingTextureUpload {
    G1VK_Texture *tex;
    uint32_t mip_count;
    VkBufferImageCopy *regions;
    size_t region_count;
    size_t offset;
    size_t size;
    uint64_t hash;
} G1VK_PendingTextureUpload;

static size_t align_up_size(size_t v, size_t a) {
    return a ? ((v + a - 1u) & ~(a - 1u)) : v;
}

static bool texture_already_pending(const G1VK_PendingTextureUpload *items, uint32_t count, const G1VK_Texture *tex) {
    for (uint32_t i = 0u; i < count; ++i) {
        if (items[i].tex == tex) {
            return true;
        }
    }
    return false;
}

static bool upload_dirty_queued_textures_for_draws(G1VK_Context *ctx) {
    if (!ctx || ctx->vk_frame_draw_count == 0u) {
        return true;
    }
    G1VK_PendingTextureUpload *items = NULL;
    uint32_t count = 0u, cap = 0u;
    uint8_t *combined = NULL;
    size_t combined_size = 0u;
    bool ok = true;

    for (uint32_t i = 0u; i < ctx->vk_frame_draw_count; ++i) {
        const G1VK_VkQueuedDraw *cmd = &ctx->vk_frame_draws[i];
        if (!cmd->textured) {
            continue;
        }
        G1VK_Texture *tex = g1vk_texture_lookup_live(ctx, cmd->texture_name);
        if (!tex || !tex->gpu_dirty) {
            continue;
        }
        uint32_t mip_count = texture_mip_count(tex);
        if (!texture_gpu_state_reusable(tex, mip_count)) {
            ok = false;
            break;
        }
        if (!texture_has_pending_shadow_pixels(tex)) {
            tex->gpu_dirty = false;
            continue;
        }
        if (texture_already_pending(items, count, tex)) {
            continue;
        }
        uint8_t *upload = NULL;
        size_t upload_size = 0u;
        VkBufferImageCopy *regions = NULL;
        size_t region_count = mip_count;
        bool partial_upload = false;
        if (mip_count == 1u && build_texture_rgba_dirty_upload_level0(tex, &upload, &upload_size, &regions)) {
            partial_upload = true;
            region_count = 1u;
        } else if (!build_texture_rgba_upload(tex, mip_count, &upload, &upload_size, &regions)) {
            ok = false;
            break;
        }
        bool do_hash = !partial_upload && texture_upload_hash_enabled(upload_size);
        uint64_t hash = do_hash ? g1vk_fnv1a64(upload, upload_size) : 0u;
        if (do_hash && tex->gpu.content_hash == hash && tex->gpu.content_bytes == (uint64_t)upload_size) {
            tex->gpu_dirty = false;
            tex->gpu.shadow_update_serial = tex->shadow_update_serial;
            texture_clear_upload_dirty_rects(tex, mip_count);
            free(upload);
            free(regions);
            continue;
        }
        if (count == cap) {
            uint32_t new_cap = cap ? cap * 2u : 8u;
            G1VK_PendingTextureUpload *np = (G1VK_PendingTextureUpload *)realloc(items, (size_t)new_cap * sizeof(items[0]));
            if (!np) {
                free(upload);
                free(regions);
                ok = false;
                break;
            }
            items = np;
            cap = new_cap;
        }
        size_t off = align_up_size(combined_size, 16u);
        uint8_t *nb = (uint8_t *)realloc(combined, off + upload_size);
        if (!nb) {
            free(upload);
            free(regions);
            ok = false;
            break;
        }
        combined = nb;
        if (off > combined_size) {
            memset(combined + combined_size, 0, off - combined_size);
        }
        memcpy(combined + off, upload, upload_size);
        for (size_t r = 0u; r < region_count; ++r) {
            regions[r].bufferOffset += (VkDeviceSize)off;
        }
        items[count].tex = tex;
        items[count].mip_count = mip_count;
        items[count].regions = regions;
        items[count].region_count = region_count;
        items[count].offset = off;
        items[count].size = upload_size;
        items[count].hash = hash;
        combined_size = off + upload_size;
        count++;
        free(upload);
    }

    if (ok && count > 0u) {
        uint64_t prof_begin = g1vk_profile_now_ns();
        if (!g1vk_gpu_buffer_upload(ctx, &ctx->texture_upload_staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, combined, combined_size)) {
            ok = false;
        } else {
            G1VK_VkDispatch *vk = &ctx->vk;
            for (uint32_t i = 0u; i < count; ++i) {
                G1VK_Texture *tex = items[i].tex;
                VkImageMemoryBarrier barrier;
                memset(&barrier, 0, sizeof(barrier));
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = tex->gpu.image;
                barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                barrier.subresourceRange.baseMipLevel = 0u;
                barrier.subresourceRange.levelCount = items[i].mip_count;
                barrier.subresourceRange.baseArrayLayer = 0u;
                barrier.subresourceRange.layerCount = 1u;
                vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
                vk->CmdCopyBufferToImage(vk->command_buffer, ctx->texture_upload_staging.buffer, tex->gpu.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)items[i].region_count, items[i].regions);
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
                tex->gpu_dirty = false;
                if (items[i].hash) {
                    tex->gpu.content_hash = items[i].hash;
                    tex->gpu.content_bytes = (uint64_t)items[i].size;
                } else {
                    tex->gpu.content_hash = 0u;
                    tex->gpu.content_bytes = 0u;
                }
                tex->gpu.shadow_update_serial = tex->shadow_update_serial;
                texture_clear_upload_dirty_rects(tex, items[i].mip_count);
            }
            uint64_t prof_end = g1vk_profile_now_ns();
            for (uint32_t i = 0u; i < count; ++i) {
                g1vk_profile_note_texture_gpu_upload(ctx, items[i].size, prof_end >= prof_begin ? prof_end - prof_begin : 0u);
            }
            const char *fp = getenv("G1VK_LOG_FASTPATH");
            if (fp && *fp && strcmp(fp, "0") != 0) {
                fprintf(stderr, "gles1vk-fastpath: batched %u dirty texture upload(s) in queued present, bytes=%zu\n", count, combined_size);
            }
        }
    }

    for (uint32_t i = 0u; i < count; ++i) {
        free(items[i].regions);
    }
    free(items);
    free(combined);
    return ok;
}

static bool preflight_queued_draws(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface || !surface->render_pass || ctx->vk_frame_draw_count == 0u ||
        ctx->vk_frame_vertex_count == 0u || ctx->vk_frame_index_count == 0u) {
        return false;
    }
    size_t vb = (size_t)ctx->vk_frame_vertex_count * sizeof(ctx->vk_frame_vertices[0]);
    size_t ib = (size_t)ctx->vk_frame_index_count * sizeof(ctx->vk_frame_indices[0]);
    if (!g1vk_gpu_buffer_upload(ctx, &ctx->vk_frame_vertices_gpu,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                ctx->vk_frame_vertices, vb) ||
        !g1vk_gpu_buffer_upload(ctx, &ctx->vk_frame_indices_gpu,
                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                ctx->vk_frame_indices, ib)) {
        return false;
    }

    G1VK_StagedDraw saved_draw;
    GLbitfield saved_caps;
    GLenum saved_src, saved_dst;
    GLboolean saved_mask[4];
    GLint saved_viewport[4];
    save_pipeline_state(ctx, &saved_draw, &saved_caps, &saved_src, &saved_dst, saved_mask, saved_viewport);
    bool ok = true;
    for (uint32_t i = 0u; i < ctx->vk_frame_draw_count && ok; ++i) {
        const G1VK_VkQueuedDraw *cmd = &ctx->vk_frame_draws[i];
        apply_queued_draw_state(ctx, cmd);
        VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        if (!simple_draw_topology(cmd->lowered_mode, &topology)) {
            ok = false;
            break;
        }
        if (cmd->textured) {
            G1VK_Texture *tex = g1vk_texture_lookup_live(ctx, cmd->texture_name);
            if (!tex || !tex->gpu.valid) {
                ok = false;
                break;
            }
            if (tex->gpu_dirty && !texture_gpu_state_reusable(tex, texture_mip_count(tex))) {
                ok = false;
                break;
            }
            if (!ensure_textured_pipeline(ctx, surface, cmd->texture_env_op)) {
                ok = false;
                break;
            }
        } else {
            if (!ensure_simple_pipeline(ctx, surface)) {
                ok = false;
                break;
            }
        }
    }
    restore_pipeline_state(ctx, &saved_draw, saved_caps, saved_src, saved_dst, saved_mask, saved_viewport);
    return ok;
}


static bool video_background_reorder_enabled(void) {
    const char *v = getenv("G1VK_DISABLE_VIDEO_BACKGROUND_REORDER");
    return !(v && *v && strcmp(v, "0") != 0);
}

static bool queued_draw_clip_bounds(const G1VK_Context *ctx, const G1VK_VkQueuedDraw *cmd,
                                    float *min_x, float *max_x, float *min_y, float *max_y) {
    if (!ctx || !cmd || !ctx->vk_frame_vertices || !ctx->vk_frame_indices || cmd->index_count == 0u) {
        return false;
    }
    bool any = false;
    float lx = 0.0f, hx = 0.0f, ly = 0.0f, hy = 0.0f;
    for (uint32_t i = 0u; i < cmd->index_count; ++i) {
        uint32_t idx = ctx->vk_frame_indices[cmd->first_index + i];
        if (idx >= ctx->vk_frame_vertex_count) { return false; }
        const G1VK_StageVertex *v = &ctx->vk_frame_vertices[idx];
        float w = v->position[3];
        if (w > -1.0e-20f && w < 1.0e-20f) { w = 1.0f; }
        float x = v->position[0] / w;
        float y = v->position[1] / w;
        if (!any) {
            lx = hx = x;
            ly = hy = y;
            any = true;
        } else {
            if (x < lx) { lx = x; }
            if (x > hx) { hx = x; }
            if (y < ly) { ly = y; }
            if (y > hy) { hy = y; }
        }
    }
    if (!any) { return false; }
    if (min_x) { *min_x = lx; }
    if (max_x) { *max_x = hx; }
    if (min_y) { *min_y = ly; }
    if (max_y) { *max_y = hy; }
    return true;
}

static bool queued_draw_is_dynamic_fullscreen_video_background(const G1VK_Context *ctx,
                                                               const G1VK_VkWindowSurface *surface,
                                                               const G1VK_VkQueuedDraw *cmd,
                                                               const G1VK_Texture *tex) {
    if (!ctx || !surface || !cmd || !tex || !cmd->textured || !tex->alive) {
        return false;
    }
    const G1VK_TextureLevel *lvl = &tex->levels[0];
    if (!lvl->defined || lvl->width <= 0 || lvl->height <= 0) {
        return false;
    }
    /* The movie decoder path updates a 320x240 RGBA texture every frame.  If
     * such a newly-written texture is a fullscreen draw, treat it as a video
     * background plane so queued Vulkan composition puts HUD/note graphics over
     * it even when the game/compat layer submits the movie draw late.
     */
    uint32_t logical_w = ctx->default_draw_framebuffer ? ctx->default_draw_framebuffer->width : surface->extent.width;
    uint32_t logical_h = ctx->default_draw_framebuffer ? ctx->default_draw_framebuffer->height : surface->extent.height;
    if ((uint32_t)lvl->width != logical_w || (uint32_t)lvl->height != logical_h || lvl->bytes < (size_t)logical_w * (size_t)logical_h * 3u) {
        return false;
    }
    if (tex->shadow_update_serial == 0u || tex->shadow_update_serial <= ctx->last_presented_texture_shadow_serial) {
        return false;
    }
    float min_x, max_x, min_y, max_y;
    if (!queued_draw_clip_bounds(ctx, cmd, &min_x, &max_x, &min_y, &max_y)) {
        return false;
    }
    return min_x <= -0.95f && max_x >= 0.95f && min_y <= -0.95f && max_y >= 0.95f;
}

static bool submit_queued_draws_and_present_ready(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index) {
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!ctx || !surface || image_index >= surface->image_count || !surface->framebuffers || !surface->framebuffers[image_index] ||
        ctx->vk_frame_draw_count == 0u || ctx->vk_frame_index_count == 0u || ctx->vk_frame_vertex_count == 0u) {
        return false;
    }
    if (!ctx->vk_frame_vertices_gpu.buffer || !ctx->vk_frame_indices_gpu.buffer) {
        return false;
    }

    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(queued-draws)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(queued-draws)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(queued-draws)", r); return false; }

    VkCommandBufferBeginInfo bi; memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(queued-draws)", r); return false; }

    if (!upload_dirty_queued_textures_for_draws(ctx)) {
        (void)vk->EndCommandBuffer(vk->command_buffer);
        return false;
    }

    VkClearValue clear; memset(&clear, 0, sizeof(clear));
    const GLfloat *cc = surface->direct_render_clear_valid ? surface->direct_render_clear_color : NULL;
    clear.color.float32[0] = cc ? cc[0] : 0.0f;
    clear.color.float32[1] = cc ? cc[1] : 0.0f;
    clear.color.float32[2] = cc ? cc[2] : 0.0f;
    clear.color.float32[3] = cc ? cc[3] : 1.0f;

    VkRenderPassBeginInfo rpbi; memset(&rpbi, 0, sizeof(rpbi));
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = surface->render_pass;
    rpbi.framebuffer = surface->framebuffers[image_index];
    rpbi.renderArea.offset.x = 0;
    rpbi.renderArea.offset.y = 0;
    rpbi.renderArea.extent = surface->extent;
    rpbi.clearValueCount = 1u;
    rpbi.pClearValues = &clear;
    vk->CmdBeginRenderPass(vk->command_buffer, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    VkBuffer vbuf = ctx->vk_frame_vertices_gpu.buffer;
    VkDeviceSize voff = 0u;
    vk->CmdBindVertexBuffers(vk->command_buffer, 0u, 1u, &vbuf, &voff);
    vk->CmdBindIndexBuffer(vk->command_buffer, ctx->vk_frame_indices_gpu.buffer, 0u, VK_INDEX_TYPE_UINT32);

    G1VK_StagedDraw saved_draw; GLbitfield saved_caps; GLenum saved_src, saved_dst; GLboolean saved_mask[4]; GLint saved_viewport[4];
    save_pipeline_state(ctx, &saved_draw, &saved_caps, &saved_src, &saved_dst, saved_mask, saved_viewport);

    bool reorder_video_background = video_background_reorder_enabled();
    bool any_video_background = false;
    if (reorder_video_background) {
        for (uint32_t i = 0u; i < ctx->vk_frame_draw_count; ++i) {
            const G1VK_VkQueuedDraw *cmd = &ctx->vk_frame_draws[i];
            G1VK_Texture *tex = cmd->textured ? g1vk_texture_lookup_live(ctx, cmd->texture_name) : NULL;
            if (queued_draw_is_dynamic_fullscreen_video_background(ctx, surface, cmd, tex)) {
                any_video_background = true;
                break;
            }
        }
    }

    uint32_t passes = any_video_background ? 2u : 1u;
    for (uint32_t pass = 0u; pass < passes; ++pass) {
        for (uint32_t i = 0u; i < ctx->vk_frame_draw_count; ++i) {
            const G1VK_VkQueuedDraw *cmd = &ctx->vk_frame_draws[i];
            G1VK_Texture *tex = NULL;
            if (cmd->textured) {
                tex = g1vk_texture_lookup_live(ctx, cmd->texture_name);
            }
            bool is_video_bg = any_video_background && queued_draw_is_dynamic_fullscreen_video_background(ctx, surface, cmd, tex);
            if (any_video_background) {
                if ((pass == 0u && !is_video_bg) || (pass == 1u && is_video_bg)) {
                    continue;
                }
            }

            apply_queued_draw_state(ctx, cmd);
            VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            if (!simple_draw_topology(cmd->lowered_mode, &topology)) {
                restore_pipeline_state(ctx, &saved_draw, saved_caps, saved_src, saved_dst, saved_mask, saved_viewport);
                vk->CmdEndRenderPass(vk->command_buffer);
                return false;
            }
            bool textured = cmd->textured;
            if (textured) {
                if (!tex || !tex->gpu.valid || tex->gpu_dirty || !ensure_textured_pipeline(ctx, surface, cmd->texture_env_op) || !surface->textured_pipeline) {
                    restore_pipeline_state(ctx, &saved_draw, saved_caps, saved_src, saved_dst, saved_mask, saved_viewport);
                    vk->CmdEndRenderPass(vk->command_buffer);
                    return false;
                }
            } else {
                if (!ensure_simple_pipeline(ctx, surface) || !surface->simple_pipeline) {
                    restore_pipeline_state(ctx, &saved_draw, saved_caps, saved_src, saved_dst, saved_mask, saved_viewport);
                    vk->CmdEndRenderPass(vk->command_buffer);
                    return false;
                }
            }
            VkViewport viewport; memset(&viewport, 0, sizeof(viewport));
            GLint vx = cmd->viewport[0], vy = cmd->viewport[1], vw = cmd->viewport[2], vh = cmd->viewport[3];
            if (vw <= 0 || vh <= 0) {
                uint32_t logical_w = 0u, logical_h = 0u;
                queued_draw_logical_size(ctx, surface, &logical_w, &logical_h);
                vx = 0; vy = 0; vw = (GLint)logical_w; vh = (GLint)logical_h;
            }
            int32_t mapped_x = 0, mapped_y = 0, mapped_w = 0, mapped_h = 0;
            map_gles_rect_to_present_rect(ctx, surface, vx, vy, vw, vh, &mapped_x, &mapped_y, &mapped_w, &mapped_h);
            viewport.x = (float)mapped_x;
            viewport.y = (float)((int32_t)surface->extent.height - (mapped_y + mapped_h));
            viewport.width = (float)mapped_w;
            viewport.height = (float)mapped_h;
            viewport.minDepth = 0.0f;
            viewport.maxDepth = 1.0f;
            VkRect2D scissor = compute_vk_scissor_from_viewport_and_gles_scissor(surface, ctx, cmd->viewport, cmd->scissor_enable, cmd->scissor);
            vk->CmdSetViewport(vk->command_buffer, 0u, 1u, &viewport);
            vk->CmdSetScissor(vk->command_buffer, 0u, 1u, &scissor);
            if (textured) {
                vk->CmdBindPipeline(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->textured_pipeline);
                VkDescriptorSet ds = tex->gpu.descriptor_set;
                vk->CmdBindDescriptorSets(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->textured_pipeline_layout, 0u, 1u, &ds, 0u, NULL);
            } else {
                vk->CmdBindPipeline(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->simple_pipeline);
            }
            vk->CmdDrawIndexed(vk->command_buffer, cmd->index_count, 1u, cmd->first_index, 0, 0u);
        }
    }
    restore_pipeline_state(ctx, &saved_draw, saved_caps, saved_src, saved_dst, saved_mask, saved_viewport);
    vk->CmdEndRenderPass(vk->command_buffer);

    if (any_video_background) {
        const char *fp = getenv("G1VK_LOG_FASTPATH");
        if (fp && *fp && strcmp(fp, "0") != 0) {
            fprintf(stderr, "gles1vk-fastpath: queued compositor drew dynamic fullscreen video background before %u overlay draw(s)\n",
                    ctx->vk_frame_draw_count > 0u ? ctx->vk_frame_draw_count - 1u : 0u);
        }
    }

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(queued-draws)", r); return false; }
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si; memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(queued-draws)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(queued-draws submit)", r); return false; }
    }
    if (surface->image_layouts && image_index < surface->image_count) { surface->image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; }
    return true;
}

G1VK_EXPORT bool g1vk_vk_window_surface_present_queued_draws(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface || !surface->swapchain_ready || !surface->swapchain || surface->image_count == 0u || ctx->vk_frame_draw_count == 0u || ctx->vk_frame_cpu_fallback) {
        return false;
    }
    if (!preflight_queued_draws(ctx, surface)) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    uint32_t image_index = 0u;
    uint64_t acquire_begin = g1vk_profile_now_ns();
    VkResult r = vk->AcquireNextImageKHR(vk->device, surface->swapchain, UINT64_MAX, surface->image_available, VK_NULL_HANDLE, &image_index);
    g1vk_profile_add_ns(ctx, &ctx->profile.present_acquire_ns, acquire_begin);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { surface->swapchain_ready = false; return false; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { log_vk_failure("vkAcquireNextImageKHR(queued-draws)", r); return false; }
    uint64_t submit_begin = g1vk_profile_now_ns();
    if (image_index >= surface->image_count || !submit_queued_draws_and_present_ready(ctx, surface, image_index)) {
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.present_submit_ns, submit_begin);
    surface->image_present_ready[image_index] = 1u;
    surface->last_image_index = image_index;
    VkPresentInfoKHR pi; memset(&pi, 0, sizeof(pi));
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1u;
    pi.pWaitSemaphores = &surface->render_finished;
    pi.swapchainCount = 1u;
    pi.pSwapchains = &surface->swapchain;
    pi.pImageIndices = &image_index;
    uint64_t present_begin = g1vk_profile_now_ns();
    r = vk->QueuePresentKHR(present_queue_for_submit(vk), &pi);
    g1vk_profile_add_ns(ctx, &ctx->profile.present_queue_ns, present_begin);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { surface->swapchain_ready = false; return false; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { log_vk_failure("vkQueuePresentKHR(queued-draws)", r); return false; }
    if (vk->QueueWaitIdle && present_wait_idle_enabled()) { uint64_t idle_begin = g1vk_profile_now_ns(); (void)vk->QueueWaitIdle(present_queue_for_submit(vk)); g1vk_profile_add_ns(ctx, &ctx->profile.present_wait_idle_ns, idle_begin); }
    surface->direct_gpu_draw_pending = false;
    surface->direct_render_clear_valid = false;
    surface->direct_frame_draw_count = 0u;
    ctx->vk_fastpath_presented_frames++;
    const char *fp_log = getenv("G1VK_LOG_FASTPATH");
    if (fp_log && *fp_log && strcmp(fp_log, "0") != 0) {
        fprintf(stderr, "gles1vk-fastpath: presented frame gpu_draws=%u vertices=%u indices=%u total_gpu_draws=%llu fallback_draws=%llu alpha_approx=%llu\n",
                ctx->vk_frame_draw_count, ctx->vk_frame_vertex_count, ctx->vk_frame_index_count,
                (unsigned long long)ctx->vk_fastpath_queued_draws,
                (unsigned long long)ctx->vk_fastpath_fallback_draws,
                (unsigned long long)ctx->vk_fastpath_alpha_approx_draws);
    }
    g1vk_vk_frame_reset(ctx);
    return true;
}

G1VK_EXPORT bool g1vk_vk_window_surface_present_simple_draw(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface || !surface->swapchain_ready || !surface->swapchain || surface->image_count == 0u ||
        !surface->direct_gpu_draw_pending) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    uint32_t image_index = 0u;
    VkResult r = vk->AcquireNextImageKHR(vk->device, surface->swapchain, UINT64_MAX, surface->image_available, VK_NULL_HANDLE, &image_index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->swapchain_ready = false;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        log_vk_failure("vkAcquireNextImageKHR(simple-draw)", r);
        return false;
    }
    if (image_index >= surface->image_count || !submit_simple_draw_and_present_ready(ctx, surface, image_index)) {
        return false;
    }
    surface->image_present_ready[image_index] = 1u;
    surface->last_image_index = image_index;
    VkPresentInfoKHR pi;
    memset(&pi, 0, sizeof(pi));
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1u;
    pi.pWaitSemaphores = &surface->render_finished;
    pi.swapchainCount = 1u;
    pi.pSwapchains = &surface->swapchain;
    pi.pImageIndices = &image_index;
    r = vk->QueuePresentKHR(present_queue_for_submit(vk), &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->swapchain_ready = false;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        log_vk_failure("vkQueuePresentKHR(simple-draw)", r);
        return false;
    }
    if (vk->QueueWaitIdle && present_wait_idle_enabled()) {
        uint64_t idle_begin = g1vk_profile_now_ns();
        (void)vk->QueueWaitIdle(present_queue_for_submit(vk));
        g1vk_profile_add_ns(ctx, &ctx->profile.present_wait_idle_ns, idle_begin);
    }
    surface->direct_gpu_draw_pending = false;
    surface->direct_render_clear_valid = false;
    surface->direct_frame_draw_count = 0u;
    return true;
}

static bool submit_renderpass_clear_and_present_ready(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index, const GLfloat color[4]) {
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!surface || image_index >= surface->image_count || !surface->render_pass || !surface->framebuffers ||
        !surface->framebuffers[image_index] || !vk->CmdBeginRenderPass || !vk->CmdEndRenderPass) {
        return false;
    }

    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(renderpass-clear)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(renderpass-clear)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(renderpass-clear)", r); return false; }

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(renderpass-clear)", r); return false; }

    VkClearValue clear;
    memset(&clear, 0, sizeof(clear));
    clear.color.float32[0] = color ? color[0] : 0.0f;
    clear.color.float32[1] = color ? color[1] : 0.0f;
    clear.color.float32[2] = color ? color[2] : 0.0f;
    clear.color.float32[3] = color ? color[3] : 1.0f;

    VkRenderPassBeginInfo rpbi;
    memset(&rpbi, 0, sizeof(rpbi));
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = surface->render_pass;
    rpbi.framebuffer = surface->framebuffers[image_index];
    rpbi.renderArea.offset.x = 0;
    rpbi.renderArea.offset.y = 0;
    rpbi.renderArea.extent = surface->extent;
    rpbi.clearValueCount = 1u;
    rpbi.pClearValues = &clear;
    vk->CmdBeginRenderPass(vk->command_buffer, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vk->CmdEndRenderPass(vk->command_buffer);

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(renderpass-clear)", r); return false; }

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(renderpass-clear)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(renderpass-clear submit)", r); return false; }
    }
    if (surface->image_layouts && image_index < surface->image_count) {
        surface->image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return true;
}

G1VK_EXPORT void g1vk_vk_window_surface_set_clear(G1VK_VkWindowSurface *surface, const GLfloat color[4]) {
    if (!surface || !color) {
        return;
    }
    surface->direct_clear_pending = true;
    surface->direct_render_clear_valid = true;
    surface->direct_frame_draw_count = 0u;
    surface->direct_gpu_draw_pending = false;
    for (uint32_t i = 0u; i < 4u; ++i) {
        GLfloat v = color[i];
        if (v < 0.0f) { v = 0.0f; }
        if (v > 1.0f) { v = 1.0f; }
        surface->direct_clear_color[i] = v;
        surface->direct_render_clear_color[i] = v;
    }
}

G1VK_EXPORT void g1vk_vk_window_surface_note_cpu_fallback(G1VK_VkWindowSurface *surface) {
    if (!surface) {
        return;
    }
    surface->direct_clear_pending = false;
    surface->direct_render_clear_valid = false;
    surface->direct_gpu_draw_pending = false;
}


static bool submit_clear_and_present_ready(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index, const GLfloat color[4]) {
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!vk->CmdClearColorImage) {
        return false;
    }

    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(clear-present)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(clear-present)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(clear-present)", r); return false; }

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(clear-present)", r); return false; }

    VkImageLayout old_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (surface->image_layouts && image_index < surface->image_count) {
        old_layout = surface->image_layouts[image_index];
    }
    cmd_image_barrier(vk, surface->images[image_index], old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      0u, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkClearColorValue clear;
    memset(&clear, 0, sizeof(clear));
    clear.float32[0] = color ? color[0] : 0.0f;
    clear.float32[1] = color ? color[1] : 0.0f;
    clear.float32[2] = color ? color[2] : 0.0f;
    clear.float32[3] = color ? color[3] : 1.0f;
    VkImageSubresourceRange range;
    memset(&range, 0, sizeof(range));
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.baseMipLevel = 0u;
    range.levelCount = 1u;
    range.baseArrayLayer = 0u;
    range.layerCount = 1u;
    vk->CmdClearColorImage(vk->command_buffer, surface->images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1u, &range);

    cmd_image_barrier(vk, surface->images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_ACCESS_TRANSFER_WRITE_BIT, 0u,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(clear-present)", r); return false; }

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(clear-present)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(clear-present submit)", r); return false; }
    }
    if (surface->image_layouts && image_index < surface->image_count) {
        surface->image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_window_surface_present_clear(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, const GLfloat color[4]) {
    if (!ctx || !surface || !surface->swapchain_ready || !surface->swapchain || surface->image_count == 0u) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    uint32_t image_index = 0u;
    VkResult r = vk->AcquireNextImageKHR(vk->device, surface->swapchain, UINT64_MAX, surface->image_available, VK_NULL_HANDLE, &image_index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->swapchain_ready = false;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        log_vk_failure("vkAcquireNextImageKHR(clear)", r);
        return false;
    }
    if (image_index >= surface->image_count) {
        return false;
    }
    if (!submit_renderpass_clear_and_present_ready(ctx, surface, image_index, color) &&
        !submit_clear_and_present_ready(ctx, surface, image_index, color)) {
        return false;
    }
    surface->image_present_ready[image_index] = 1u;
    surface->last_image_index = image_index;

    VkPresentInfoKHR pi;
    memset(&pi, 0, sizeof(pi));
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1u;
    pi.pWaitSemaphores = &surface->render_finished;
    pi.swapchainCount = 1u;
    pi.pSwapchains = &surface->swapchain;
    pi.pImageIndices = &image_index;
    r = vk->QueuePresentKHR(present_queue_for_submit(vk), &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->swapchain_ready = false;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        log_vk_failure("vkQueuePresentKHR(clear)", r);
        return false;
    }
    /* QueuePresentKHR already waits on render_finished. Avoid QueueWaitIdle
     * here so the CPU can start the next emulated frame while the compositor
     * consumes the image. The command fence is waited/reset at the next submit.
     */
    return true;
}


static void compute_present_dest_rect(uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h,
                                      uint32_t *out_x, uint32_t *out_y, uint32_t *out_w, uint32_t *out_h) {
    uint32_t dest_w = dst_w, dest_h = dst_h, dest_x = 0u, dest_y = 0u;
    const char *mode = present_scale_mode();
    bool stretch = str_eq_ci(mode, "stretch") || str_eq_ci(mode, "fill");
    bool integer = str_eq_ci(mode, "integer") || str_eq_ci(mode, "integer-scaling");
    if (!stretch && src_w && src_h && dst_w && dst_h) {
        if (integer) {
            uint32_t sx = dst_w / src_w;
            uint32_t sy = dst_h / src_h;
            uint32_t sc = sx < sy ? sx : sy;
            if (sc == 0u) { sc = 1u; }
            dest_w = src_w * sc;
            dest_h = src_h * sc;
            if (dest_w > dst_w) { dest_w = dst_w; }
            if (dest_h > dst_h) { dest_h = dst_h; }
        } else {
            uint64_t by_w_h = (uint64_t)dst_w * (uint64_t)src_h;
            uint64_t by_h_w = (uint64_t)dst_h * (uint64_t)src_w;
            if (by_w_h <= by_h_w) {
                dest_w = dst_w;
                dest_h = (uint32_t)(((uint64_t)dst_w * src_h) / src_w);
            } else {
                dest_h = dst_h;
                dest_w = (uint32_t)(((uint64_t)dst_h * src_w) / src_h);
            }
            if (dest_w == 0u) { dest_w = 1u; }
            if (dest_h == 0u) { dest_h = 1u; }
        }
        if (dest_w < dst_w) { dest_x = (dst_w - dest_w) / 2u; }
        if (dest_h < dst_h) { dest_y = (dst_h - dest_h) / 2u; }
    }
    if (out_x) { *out_x = dest_x; }
    if (out_y) { *out_y = dest_y; }
    if (out_w) { *out_w = dest_w; }
    if (out_h) { *out_h = dest_h; }
}

static bool fast_framebuffer_texture_present_enabled(void) {
    const char *v = getenv("G1VK_DISABLE_FAST_FB_PRESENT");
    return !(v && *v && strcmp(v, "0") != 0);
}

static bool update_present_framebuffer_texture(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, const G1VK_Framebuffer *fb) {
    if (!ctx || !surface || !fb || !fb->color_rgba8 || fb->width == 0u || fb->height == 0u) {
        return false;
    }
    if (!surface->present_fb_texture) {
        surface->present_fb_texture = (G1VK_Texture *)calloc(1u, sizeof(*surface->present_fb_texture));
        if (!surface->present_fb_texture) { return false; }
    }
    size_t bytes = (size_t)fb->width * (size_t)fb->height * 4u;
    bool size_changed = surface->present_fb_width != fb->width || surface->present_fb_height != fb->height || !surface->present_fb_pixels;
    if (size_changed) {
        if (surface->present_fb_texture->gpu.valid || surface->present_fb_texture->gpu.image) {
            g1vk_vk_texture_destroy(ctx, surface->present_fb_texture);
        }
        free(surface->present_fb_pixels);
        surface->present_fb_pixels = (uint8_t *)malloc(bytes);
        if (!surface->present_fb_pixels) {
            surface->present_fb_width = surface->present_fb_height = 0u;
            surface->present_fb_needs_upload = false;
            return false;
        }
        surface->present_fb_width = fb->width;
        surface->present_fb_height = fb->height;
    }

    G1VK_Texture *tex = surface->present_fb_texture;
    tex->alive = true;
    tex->name = 0xFFFFFFFEu;
    tex->min_filter = GL_LINEAR;
    tex->mag_filter = GL_LINEAR;
    tex->wrap_s = GL_CLAMP_TO_EDGE;
    tex->wrap_t = GL_CLAMP_TO_EDGE;
    tex->generate_mipmap = false;
    tex->levels[0].defined = true;
    tex->levels[0].width = (GLsizei)fb->width;
    tex->levels[0].height = (GLsizei)fb->height;
    tex->levels[0].internal_format = GL_RGBA;
    tex->levels[0].format = GL_RGBA;
    tex->levels[0].type = GL_UNSIGNED_BYTE;
    tex->levels[0].bytes = bytes;
    tex->levels[0].pixels = surface->present_fb_pixels;
    for (uint32_t i = 1u; i < G1VK_MAX_TEXTURE_LEVELS; ++i) {
        tex->levels[i].defined = false;
        tex->levels[i].pixels = NULL;
    }

    bool need_pixels = size_changed || fb->dirty_valid || !tex->gpu.valid;
    if (need_pixels) {
        memcpy(surface->present_fb_pixels, fb->color_rgba8, bytes);
    }

    if (!tex->gpu.valid) {
        /* First use still goes through the generic texture path to allocate the
         * image/view/sampler/descriptor. Subsequent frames update this image in
         * the same command buffer as presentation, avoiding a second submit and
         * fence wait per frame.
         */
        tex->gpu_dirty = true;
        surface->present_fb_needs_upload = false;
        return g1vk_vk_texture_ensure(ctx, tex);
    }

    tex->gpu_dirty = false;
    surface->present_fb_needs_upload = need_pixels;
    return true;
}
static bool submit_framebuffer_texture_quad_and_present_ready(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index, const G1VK_Framebuffer *fb) {
    if (!ctx || !surface || !fb || image_index >= surface->image_count || !surface->render_pass ||
        !surface->framebuffers || !surface->framebuffers[image_index]) {
        return false;
    }
    if (!fast_framebuffer_texture_present_enabled()) {
        return false;
    }
    if (!update_present_framebuffer_texture(ctx, surface, fb)) {
        return false;
    }

    G1VK_VkDispatch *vk = &ctx->vk;
    uint32_t dest_x = 0u, dest_y = 0u, dest_w = surface->extent.width, dest_h = surface->extent.height;
    compute_present_dest_rect(fb->width, fb->height, surface->extent.width, surface->extent.height, &dest_x, &dest_y, &dest_w, &dest_h);

    G1VK_StageVertex verts[4];
    memset(verts, 0, sizeof(verts));
    const float pos[4][4] = {
        {-1.0f, -1.0f, 0.0f, 1.0f},
        { 1.0f, -1.0f, 0.0f, 1.0f},
        { 1.0f,  1.0f, 0.0f, 1.0f},
        {-1.0f,  1.0f, 0.0f, 1.0f}
    };
    const float tc[4][4] = {
        {0.0f, 0.0f, 0.0f, 1.0f},
        {1.0f, 0.0f, 0.0f, 1.0f},
        {1.0f, 1.0f, 0.0f, 1.0f},
        {0.0f, 1.0f, 0.0f, 1.0f}
    };
    for (uint32_t i = 0u; i < 4u; ++i) {
        memcpy(verts[i].position, pos[i], sizeof(pos[i]));
        for (uint32_t c = 0u; c < 4u; ++c) { verts[i].color[c] = 1.0f; }
        memcpy(verts[i].texcoord[0], tc[i], sizeof(tc[i]));
    }
    uint32_t indices[6] = {0u, 1u, 2u, 0u, 2u, 3u};
    if (!surface->present_quad_vertices.buffer &&
        !g1vk_gpu_buffer_upload(ctx, &surface->present_quad_vertices,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                verts, sizeof(verts))) {
        return false;
    }
    if (!surface->present_quad_indices.buffer &&
        !g1vk_gpu_buffer_upload(ctx, &surface->present_quad_indices,
                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                indices, sizeof(indices))) {
        return false;
    }

    G1VK_StagedDraw saved_draw; GLbitfield saved_caps; GLenum saved_src, saved_dst; GLboolean saved_mask[4]; GLint saved_viewport[4];
    save_pipeline_state(ctx, &saved_draw, &saved_caps, &saved_src, &saved_dst, saved_mask, saved_viewport);
    ctx->last_draw.lowered_mode = GL_TRIANGLES;
    ctx->enabled_caps &= ~G1VK_CAP_BLEND;
    ctx->blend_src = GL_ONE;
    ctx->blend_dst = GL_ZERO;
    for (uint32_t i = 0u; i < 4u; ++i) { ctx->color_mask[i] = GL_TRUE; }
    ctx->viewport[0] = (GLint)dest_x;
    ctx->viewport[1] = (GLint)dest_y;
    ctx->viewport[2] = (GLint)dest_w;
    ctx->viewport[3] = (GLint)dest_h;
    bool pipe_ok = ensure_textured_pipeline(ctx, surface, G1VK_FAST_TEXENV_MODULATE);
    restore_pipeline_state(ctx, &saved_draw, saved_caps, saved_src, saved_dst, saved_mask, saved_viewport);
    if (!pipe_ok || !surface->textured_pipeline) {
        return false;
    }

    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(fb-tex-present)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(fb-tex-present)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(fb-tex-present)", r); return false; }

    VkCommandBufferBeginInfo bi; memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(fb-tex-present)", r); return false; }

    if (surface->present_fb_needs_upload) {
        size_t bytes = (size_t)fb->width * (size_t)fb->height * 4u;
        uint64_t upload_begin = g1vk_profile_now_ns();
        if (!g1vk_gpu_buffer_upload(ctx, &surface->present_upload, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    surface->present_fb_pixels, bytes)) {
            return false;
        }
        g1vk_profile_add_ns(ctx, &ctx->profile.framebuffer_upload_ns, upload_begin);
        VkImageMemoryBarrier barrier;
        memset(&barrier, 0, sizeof(barrier));
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = surface->present_fb_texture->gpu.image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0u;
        barrier.subresourceRange.levelCount = 1u;
        barrier.subresourceRange.baseArrayLayer = 0u;
        barrier.subresourceRange.layerCount = 1u;
        vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
        VkBufferImageCopy region;
        memset(&region, 0, sizeof(region));
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0u;
        region.imageSubresource.baseArrayLayer = 0u;
        region.imageSubresource.layerCount = 1u;
        region.imageExtent.width = fb->width;
        region.imageExtent.height = fb->height;
        region.imageExtent.depth = 1u;
        vk->CmdCopyBufferToImage(vk->command_buffer, surface->present_upload.buffer,
                                 surface->present_fb_texture->gpu.image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vk->CmdPipelineBarrier(vk->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, NULL, 0u, NULL, 1u, &barrier);
        surface->present_fb_needs_upload = false;
    }

    VkClearValue clear; memset(&clear, 0, sizeof(clear));
    clear.color.float32[3] = 1.0f;
    VkRenderPassBeginInfo rpbi; memset(&rpbi, 0, sizeof(rpbi));
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = surface->render_pass;
    rpbi.framebuffer = surface->framebuffers[image_index];
    rpbi.renderArea.offset.x = 0;
    rpbi.renderArea.offset.y = 0;
    rpbi.renderArea.extent = surface->extent;
    rpbi.clearValueCount = 1u;
    rpbi.pClearValues = &clear;
    vk->CmdBeginRenderPass(vk->command_buffer, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport; memset(&viewport, 0, sizeof(viewport));
    viewport.x = (float)dest_x;
    viewport.y = (float)((int32_t)surface->extent.height - ((int32_t)dest_y + (int32_t)dest_h));
    viewport.width = (float)dest_w;
    viewport.height = (float)dest_h;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    VkRect2D scissor; memset(&scissor, 0, sizeof(scissor));
    scissor.offset.x = (int32_t)dest_x;
    scissor.offset.y = (int32_t)((int32_t)surface->extent.height - ((int32_t)dest_y + (int32_t)dest_h));
    scissor.extent.width = dest_w;
    scissor.extent.height = dest_h;
    vk->CmdSetViewport(vk->command_buffer, 0u, 1u, &viewport);
    vk->CmdSetScissor(vk->command_buffer, 0u, 1u, &scissor);
    VkBuffer vbuf = surface->present_quad_vertices.buffer;
    VkDeviceSize voff = 0u;
    vk->CmdBindVertexBuffers(vk->command_buffer, 0u, 1u, &vbuf, &voff);
    vk->CmdBindIndexBuffer(vk->command_buffer, surface->present_quad_indices.buffer, 0u, VK_INDEX_TYPE_UINT32);
    vk->CmdBindPipeline(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->textured_pipeline);
    VkDescriptorSet ds = surface->present_fb_texture->gpu.descriptor_set;
    vk->CmdBindDescriptorSets(vk->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface->textured_pipeline_layout, 0u, 1u, &ds, 0u, NULL);
    vk->CmdDrawIndexed(vk->command_buffer, 6u, 1u, 0u, 0, 0u);
    vk->CmdEndRenderPass(vk->command_buffer);

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(fb-tex-present)", r); return false; }
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si; memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(fb-tex-present)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(fb-tex-present submit)", r); return false; }
    }
    if (surface->image_layouts && image_index < surface->image_count) { surface->image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; }
    g1vk_framebuffer_reset_dirty((G1VK_Framebuffer *)fb);
    g1vk_profile_note_framebuffer_copy(ctx, fb->width * fb->height, (size_t)fb->width * (size_t)fb->height * 4u);
    {
        const char *fp = getenv("G1VK_LOG_FASTPATH");
        if (fp && *fp && strcmp(fp, "0") != 0) {
            fprintf(stderr, "gles1vk-fastpath: fast framebuffer texture present %ux%u -> %ux%u dest=%u,%u %ux%u\n",
                    fb->width, fb->height, surface->extent.width, surface->extent.height, dest_x, dest_y, dest_w, dest_h);
        }
    }
    return true;
}

static bool submit_framebuffer_copy_and_present_ready(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t image_index, const G1VK_Framebuffer *fb) {
    G1VK_VkDispatch *vk = &ctx->vk;
    if (!fb || !fb->color_rgba8) {
        return submit_present_ready_barrier(ctx, surface, image_index);
    }

    /* Critical performance path for scaled windows: never CPU-resample the
     * logical 320x240 framebuffer into a full-size swapchain image unless the
     * user explicitly disables the fast path.  The old path copied 30+ MB/frame
     * on HiDPI/fullscreen surfaces and was the cause of the 26-29 FPS title
     * screen on high-end GPUs.
     */
    if ((fb->width != surface->extent.width || fb->height != surface->extent.height) &&
        submit_framebuffer_texture_quad_and_present_ready(ctx, surface, image_index, fb)) {
        return true;
    }

    uint32_t dirty_x0 = 0u;
    uint32_t dirty_y0 = 0u;
    uint32_t dirty_x1 = surface->extent.width;
    uint32_t dirty_y1 = surface->extent.height;
    if (fb->width == surface->extent.width && fb->height == surface->extent.height && fb->dirty_valid) {
        dirty_x0 = fb->dirty_x0;
        dirty_y0 = fb->dirty_y0;
        dirty_x1 = fb->dirty_x1;
        dirty_y1 = fb->dirty_y1;
    } else if (fb->width == surface->extent.width && fb->height == surface->extent.height && !fb->dirty_valid) {
        return submit_present_ready_barrier(ctx, surface, image_index);
    }

    uint8_t *converted = NULL;
    size_t converted_size = 0u;
    uint64_t convert_begin = g1vk_profile_now_ns();
    if (!framebuffer_to_swapchain_region_bytes(fb, surface->image_format, surface->extent.width, surface->extent.height,
                                               &dirty_x0, &dirty_y0, &dirty_x1, &dirty_y1, &converted, &converted_size)) {
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.framebuffer_convert_ns, convert_begin);
    uint32_t copy_width = dirty_x1 - dirty_x0;
    uint32_t copy_height = dirty_y1 - dirty_y0;
    g1vk_profile_note_framebuffer_copy(ctx, copy_width * copy_height, converted_size);
    uint64_t upload_begin = g1vk_profile_now_ns();
    bool uploaded = g1vk_gpu_buffer_upload(ctx, &surface->present_upload, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, converted, converted_size);
    g1vk_profile_add_ns(ctx, &ctx->profile.framebuffer_upload_ns, upload_begin);
    free(converted);
    if (!uploaded) {
        return false;
    }

    VkResult r = vk->WaitForFences(vk->device, 1, &vk->command_fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(copy-present)", r); return false; }
    r = vk->ResetFences(vk->device, 1, &vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetFences(copy-present)", r); return false; }
    r = vk->ResetCommandBuffer(vk->command_buffer, 0);
    if (r != VK_SUCCESS) { log_vk_failure("vkResetCommandBuffer(copy-present)", r); return false; }

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    r = vk->BeginCommandBuffer(vk->command_buffer, &bi);
    if (r != VK_SUCCESS) { log_vk_failure("vkBeginCommandBuffer(copy-present)", r); return false; }

    VkImageLayout old_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (surface->image_layouts && image_index < surface->image_count) {
        old_layout = surface->image_layouts[image_index];
    }
    cmd_image_barrier(vk, surface->images[image_index], old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      0u, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkBufferImageCopy region;
    memset(&region, 0, sizeof(region));
    region.bufferOffset = 0u;
    region.bufferRowLength = 0u;
    region.bufferImageHeight = 0u;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0u;
    region.imageSubresource.baseArrayLayer = 0u;
    region.imageSubresource.layerCount = 1u;
    region.imageOffset.x = (int32_t)dirty_x0;
    region.imageOffset.y = (int32_t)(surface->extent.height - dirty_y1);
    region.imageOffset.z = 0;
    region.imageExtent.width = copy_width;
    region.imageExtent.height = copy_height;
    region.imageExtent.depth = 1u;
    vk->CmdCopyBufferToImage(vk->command_buffer, surface->present_upload.buffer, surface->images[image_index],
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

    cmd_image_barrier(vk, surface->images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_ACCESS_TRANSFER_WRITE_BIT, 0u,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

    r = vk->EndCommandBuffer(vk->command_buffer);
    if (r != VK_SUCCESS) { log_vk_failure("vkEndCommandBuffer(copy-present)", r); return false; }

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &surface->image_available;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &vk->command_buffer;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &surface->render_finished;
    r = vk->QueueSubmit(vk->queue, 1u, &si, vk->command_fence);
    if (r != VK_SUCCESS) { log_vk_failure("vkQueueSubmit(copy-present)", r); return false; }
    if (immediate_submit_wait_enabled()) {
        r = vk->WaitForFences(vk->device, 1u, &vk->command_fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) { log_vk_failure("vkWaitForFences(copy-present submit)", r); return false; }
    }
    if (surface->image_layouts && image_index < surface->image_count) {
        surface->image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_window_surface_present_framebuffer(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, const G1VK_Framebuffer *fb) {
    if (!ctx || !surface || !surface->swapchain_ready || !surface->swapchain || surface->image_count == 0u) {
        return false;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    uint32_t image_index = 0u;
    uint64_t acquire_begin = g1vk_profile_now_ns();
    VkResult r = vk->AcquireNextImageKHR(vk->device, surface->swapchain, UINT64_MAX, surface->image_available, VK_NULL_HANDLE, &image_index);
    g1vk_profile_add_ns(ctx, &ctx->profile.present_acquire_ns, acquire_begin);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->swapchain_ready = false;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        log_vk_failure("vkAcquireNextImageKHR", r);
        return false;
    }
    if (image_index >= surface->image_count) {
        return false;
    }
    uint64_t submit_begin = g1vk_profile_now_ns();
    if (!submit_framebuffer_copy_and_present_ready(ctx, surface, image_index, fb)) {
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.present_submit_ns, submit_begin);
    surface->image_present_ready[image_index] = 1u;
    surface->last_image_index = image_index;

    VkPresentInfoKHR pi;
    memset(&pi, 0, sizeof(pi));
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1u;
    pi.pWaitSemaphores = &surface->render_finished;
    pi.swapchainCount = 1u;
    pi.pSwapchains = &surface->swapchain;
    pi.pImageIndices = &image_index;
    uint64_t present_begin = g1vk_profile_now_ns();
    r = vk->QueuePresentKHR(present_queue_for_submit(vk), &pi);
    g1vk_profile_add_ns(ctx, &ctx->profile.present_queue_ns, present_begin);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->swapchain_ready = false;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        log_vk_failure("vkQueuePresentKHR", r);
        return false;
    }
    if (fb) {
        g1vk_framebuffer_reset_dirty((G1VK_Framebuffer *)fb);
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_window_surface_present(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    return g1vk_vk_window_surface_present_framebuffer(ctx, surface, NULL);
}


G1VK_EXPORT void g1vk_vk_destroy_window_surface(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx || !surface) {
        if (surface) {
            memset(surface, 0, sizeof(*surface));
        }
        return;
    }
    g1vk_vk_destroy_swapchain_only(ctx, surface);
    if (surface->present_fb_texture) {
        g1vk_vk_texture_destroy(ctx, surface->present_fb_texture);
        free(surface->present_fb_texture);
        surface->present_fb_texture = NULL;
    }
    free(surface->present_fb_pixels);
    surface->present_fb_pixels = NULL;
    g1vk_gpu_buffer_destroy(ctx, &surface->present_quad_vertices);
    g1vk_gpu_buffer_destroy(ctx, &surface->present_quad_indices);
    if (surface->surface != VK_NULL_HANDLE && ctx->vk.instance && ctx->vk.DestroySurfaceKHR) {
        ctx->vk.DestroySurfaceKHR(ctx->vk.instance, surface->surface, NULL);
    }
    memset(surface, 0, sizeof(*surface));
}

bool g1vk_gpu_buffer_upload(G1VK_Context *ctx, G1VK_GpuBuffer *dst, VkFlags usage, const void *data, size_t size) {
    if (!ctx || !dst || !ctx->vk.ready || size == 0) {
        return false;
    }
    uint64_t prof_begin = g1vk_profile_now_ns();
    G1VK_VkDispatch *vk = &ctx->vk;
    if (dst->buffer && ((VkDeviceSize)size > dst->size || dst->usage != usage)) {
        g1vk_gpu_buffer_destroy(ctx, dst);
    }
    if (!dst->buffer) {
        VkBufferCreateInfo bci;
        memset(&bci, 0, sizeof(bci));
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = grow_upload_buffer_size(size);
        bci.usage = usage;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = vk->CreateBuffer(vk->device, &bci, NULL, &dst->buffer);
        if (r != VK_SUCCESS) {
            log_vk_failure("vkCreateBuffer", r);
            return false;
        }
        VkMemoryRequirements req;
        memset(&req, 0, sizeof(req));
        vk->GetBufferMemoryRequirements(vk->device, dst->buffer, &req);
        uint32_t memory_type = 0;
        if (!find_host_upload_memory_type(vk, req.memoryTypeBits, vk->FlushMappedMemoryRanges != NULL, &memory_type)) {
            g1vk_gpu_buffer_destroy(ctx, dst);
            return false;
        }
        VkMemoryAllocateInfo mai;
        memset(&mai, 0, sizeof(mai));
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = memory_type;
        r = vk->AllocateMemory(vk->device, &mai, NULL, &dst->memory);
        if (r != VK_SUCCESS) {
            log_vk_failure("vkAllocateMemory", r);
            g1vk_gpu_buffer_destroy(ctx, dst);
            return false;
        }
        r = vk->BindBufferMemory(vk->device, dst->buffer, dst->memory, 0);
        if (r != VK_SUCCESS) {
            log_vk_failure("vkBindBufferMemory", r);
            g1vk_gpu_buffer_destroy(ctx, dst);
            return false;
        }
        dst->size = bci.size;
        dst->usage = usage;
        dst->memory_flags = vk->memory_properties.memoryTypes[memory_type].propertyFlags;
    }

    if (data) {
        if (!dst->mapped) {
            VkResult r = vk->MapMemory(vk->device, dst->memory, 0, VK_WHOLE_SIZE, 0, &dst->mapped);
            if (r != VK_SUCCESS || !dst->mapped) {
                log_vk_failure("vkMapMemory", r);
                return false;
            }
        }
        memcpy(dst->mapped, data, size);
        if ((dst->memory_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) == 0u) {
            if (!vk->FlushMappedMemoryRanges) {
                return false;
            }
            VkMappedMemoryRange range;
            memset(&range, 0, sizeof(range));
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = dst->memory;
            range.offset = 0u;
            range.size = VK_WHOLE_SIZE;
            VkResult r = vk->FlushMappedMemoryRanges(vk->device, 1u, &range);
            if (r != VK_SUCCESS) {
                log_vk_failure("vkFlushMappedMemoryRanges", r);
                return false;
            }
        }
    }
    g1vk_profile_note_gpu_upload(ctx, size);
    g1vk_profile_add_ns(ctx, &ctx->profile.draw_upload_ns, prof_begin);
    return true;
}

void g1vk_gpu_buffer_destroy(G1VK_Context *ctx, G1VK_GpuBuffer *buf) {
    if (!ctx || !buf || !ctx->vk.ready) {
        if (buf) {
            memset(buf, 0, sizeof(*buf));
        }
        return;
    }
    G1VK_VkDispatch *vk = &ctx->vk;
    if (buf->mapped && buf->memory && vk->UnmapMemory) {
        vk->UnmapMemory(vk->device, buf->memory);
        buf->mapped = NULL;
    }
    if (buf->buffer && vk->DestroyBuffer) {
        vk->DestroyBuffer(vk->device, buf->buffer, NULL);
    }
    if (buf->memory && vk->FreeMemory) {
        vk->FreeMemory(vk->device, buf->memory, NULL);
    }
    memset(buf, 0, sizeof(*buf));
}
