#ifndef GLES1VK_INTERNAL_H
#define GLES1VK_INTERNAL_H

#include <GLES/gl.h>
#include <EGL/egl.h>
#include "vk_min.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define G1VK_EXPORT __attribute__((visibility("default")))
#else
#define G1VK_EXPORT
#endif

#define G1VK_MAX_BUFFERS 65536u
#define G1VK_MAX_TEXTURES 65536u
#define G1VK_MAX_FRAMEBUFFERS 65536u
#define G1VK_MAX_RENDERBUFFERS 65536u
#define G1VK_MAX_TEXTURE_UNITS 4u
#define G1VK_MATRIX_STACK_MAX 32u
#define G1VK_ERR_QUEUE_MAX 8u
#define G1VK_MAX_TEXTURE_LEVELS 12u
#define G1VK_MAX_TEXTURE_SIZE_VALUE 4096u
#define G1VK_MAX_LIGHTS 8u
#define G1VK_MAX_CLIP_PLANES 6u

#define G1VK_CAP_TEXTURE_2D   (1u << 0)
#define G1VK_CAP_BLEND        (1u << 1)
#define G1VK_CAP_CULL_FACE    (1u << 2)
#define G1VK_CAP_DEPTH_TEST   (1u << 3)
#define G1VK_CAP_STENCIL_TEST (1u << 4)
#define G1VK_CAP_SCISSOR_TEST (1u << 5)
#define G1VK_CAP_ALPHA_TEST   (1u << 6)
#define G1VK_CAP_FOG          (1u << 7)
#define G1VK_CAP_LIGHTING     (1u << 8)
#define G1VK_CAP_DITHER       (1u << 9)
#define G1VK_CAP_NORMALIZE    (1u << 10)
#define G1VK_CAP_RESCALE_NORMAL (1u << 11)
#define G1VK_CAP_COLOR_MATERIAL (1u << 12)
#define G1VK_CAP_POLYGON_OFFSET_FILL (1u << 13)
#define G1VK_CAP_POINT_SPRITE (1u << 14)
#define G1VK_CAP_POINT_SMOOTH (1u << 15)
#define G1VK_CAP_LINE_SMOOTH (1u << 16)
#define G1VK_CAP_MULTISAMPLE (1u << 17)
#define G1VK_CAP_SAMPLE_ALPHA_TO_COVERAGE (1u << 18)
#define G1VK_CAP_SAMPLE_ALPHA_TO_ONE (1u << 19)
#define G1VK_CAP_SAMPLE_COVERAGE (1u << 20)
#define G1VK_CAP_COLOR_LOGIC_OP (1u << 21)


#define G1VK_PROFILE_FALLBACK_REASON_COUNT 16u
#define G1VK_PIPELINE_CACHE_SIZE 32u

typedef struct G1VK_ProfileStats {
    uint64_t frame_no;
    uint64_t frame_begin_ns;
    uint64_t frame_wall_ns;
    uint64_t egl_swap_ns;
    uint64_t draw_stage_ns;
    uint64_t draw_lower_ns;
    uint64_t draw_upload_ns;
    uint64_t draw_raster_ns;
    uint64_t vk_queue_build_ns;
    uint64_t texture_shadow_ns;
    uint64_t texture_gpu_ns;
    uint64_t framebuffer_convert_ns;
    uint64_t framebuffer_upload_ns;
    uint64_t present_acquire_ns;
    uint64_t present_submit_ns;
    uint64_t present_queue_ns;
    uint64_t present_wait_idle_ns;
    uint64_t draws;
    uint64_t draw_arrays;
    uint64_t draw_elements;
    uint64_t gpu_queued_draws;
    uint64_t cpu_fallback_draws;
    uint64_t vertices;
    uint64_t indices;
    uint64_t staged_client_bytes;
    uint64_t gpu_upload_calls;
    uint64_t gpu_upload_bytes;
    uint64_t texture_shadow_uploads;
    uint64_t texture_shadow_bytes;
    uint64_t texture_gpu_uploads;
    uint64_t texture_gpu_bytes;
    uint64_t framebuffer_copy_calls;
    uint64_t framebuffer_copy_bytes;
    uint64_t framebuffer_copy_pixels;
    uint64_t fallback_reasons[G1VK_PROFILE_FALLBACK_REASON_COUNT];
} G1VK_ProfileStats;

typedef struct G1VK_VkDispatch {
    void *libvulkan;
    bool ready;
    bool attempted;
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    VkQueue present_queue;
    uint32_t queue_family;
    uint32_t present_queue_family;
    VkCommandPool command_pool;
    VkCommandBuffer command_buffer;
    VkFence command_fence;
    bool command_recording;
    VkPhysicalDeviceMemoryProperties memory_properties;
    bool has_khr_surface;
    bool has_khr_xlib_surface;
    bool has_khr_xcb_surface;
    bool has_khr_wayland_surface;
    bool has_khr_android_surface;
    bool has_khr_display;
    bool has_khr_swapchain;

    PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
    PFN_vkCreateInstance CreateInstance;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
    PFN_vkCreateDevice CreateDevice;
    PFN_vkDestroyDevice DestroyDevice;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkDeviceWaitIdle DeviceWaitIdle;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkCreateSemaphore CreateSemaphore;
    PFN_vkDestroySemaphore DestroySemaphore;
    PFN_vkCreateImageView CreateImageView;
    PFN_vkDestroyImageView DestroyImageView;
    PFN_vkCreateSampler CreateSampler;
    PFN_vkDestroySampler DestroySampler;
    PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
    PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout;
    PFN_vkCreateDescriptorPool CreateDescriptorPool;
    PFN_vkDestroyDescriptorPool DestroyDescriptorPool;
    PFN_vkAllocateDescriptorSets AllocateDescriptorSets;
    PFN_vkUpdateDescriptorSets UpdateDescriptorSets;
    PFN_vkCreateRenderPass CreateRenderPass;
    PFN_vkDestroyRenderPass DestroyRenderPass;
    PFN_vkCreateFramebuffer CreateFramebuffer;
    PFN_vkDestroyFramebuffer DestroyFramebuffer;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkMapMemory MapMemory;
    PFN_vkUnmapMemory UnmapMemory;
    PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges;
    PFN_vkCreateCommandPool CreateCommandPool;
    PFN_vkDestroyCommandPool DestroyCommandPool;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
    PFN_vkFreeCommandBuffers FreeCommandBuffers;
    PFN_vkResetCommandPool ResetCommandPool;
    PFN_vkBeginCommandBuffer BeginCommandBuffer;
    PFN_vkEndCommandBuffer EndCommandBuffer;
    PFN_vkResetCommandBuffer ResetCommandBuffer;
    PFN_vkCreateFence CreateFence;
    PFN_vkDestroyFence DestroyFence;
    PFN_vkWaitForFences WaitForFences;
    PFN_vkResetFences ResetFences;
    PFN_vkQueueSubmit QueueSubmit;
    PFN_vkQueueWaitIdle QueueWaitIdle;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
    PFN_vkCmdClearColorImage CmdClearColorImage;
    PFN_vkCmdBeginRenderPass CmdBeginRenderPass;
    PFN_vkCmdEndRenderPass CmdEndRenderPass;
    PFN_vkCreateShaderModule CreateShaderModule;
    PFN_vkDestroyShaderModule DestroyShaderModule;
    PFN_vkCreatePipelineLayout CreatePipelineLayout;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
    PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
    PFN_vkDestroyPipeline DestroyPipeline;
    PFN_vkCmdBindPipeline CmdBindPipeline;
    PFN_vkCmdSetViewport CmdSetViewport;
    PFN_vkCmdSetScissor CmdSetScissor;
    PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers;
    PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer;
    PFN_vkCmdDraw CmdDraw;
    PFN_vkCmdDrawIndexed CmdDrawIndexed;
    PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR;
    PFN_vkCreateXlibSurfaceKHR CreateXlibSurfaceKHR;
    PFN_vkCreateXcbSurfaceKHR CreateXcbSurfaceKHR;
    PFN_vkCreateWaylandSurfaceKHR CreateWaylandSurfaceKHR;
    PFN_vkCreateAndroidSurfaceKHR CreateAndroidSurfaceKHR;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR;
    PFN_vkQueuePresentKHR QueuePresentKHR;
} G1VK_VkDispatch;

typedef struct G1VK_GpuBuffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkDeviceSize size;
    VkFlags usage;
    VkFlags memory_flags;
    void *mapped;
} G1VK_GpuBuffer;

typedef enum G1VK_FastTexEnvOp {
    G1VK_FAST_TEXENV_MODULATE = 0,
    G1VK_FAST_TEXENV_REPLACE = 1,
    G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE = 2,
    G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE_ATEST_GT0 = 3,
    G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE = 4,
    /* Same fragment shader as MODULATE, but vertex alpha is forced to 1.0 so
     * output alpha is texture alpha. Exact for COMBINE RGB=MODULATE,
     * ALPHA=REPLACE(TEXTURE).
     */
    G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE = 5,
    /* Same fragment shader as MODULATE, with vertex RGB forced to white and
     * vertex alpha preserved. Exact for GL_DECAL when the texture has no alpha
     * channel, because At is effectively 1.
     */
    G1VK_FAST_TEXENV_DECAL_OPAQUE = 6,
    /* Same fragment shader as COMBINE_ADD_ALPHA_MODULATE, but vertex alpha is
     * forced to 1.0 so output alpha is texture alpha.
     */
    G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE = 7,
    G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE_ATEST_GT0 = 8,
    /* Exact alpha-test > 0 variants.  They keep the original texture-env
     * preprocessing semantics but select a fragment shader that discards
     * zero-alpha fragments, avoiding the CPU framebuffer fallback for the
     * common GLES1 sprite-mask path.
     */
    G1VK_FAST_TEXENV_MODULATE_ATEST_GT0 = 9,
    G1VK_FAST_TEXENV_REPLACE_ATEST_GT0 = 10,
    G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE_ATEST_GT0 = 11,
    G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE_ATEST_GT0 = 12,
    G1VK_FAST_TEXENV_DECAL_OPAQUE_ATEST_GT0 = 13
} G1VK_FastTexEnvOp;

typedef struct G1VK_VkPipelineCacheEntry {
    bool valid;
    bool textured;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkFormat format;
    VkPrimitiveTopology topology;
    bool blend_enable;
    GLenum blend_src;
    GLenum blend_dst;
    GLboolean color_mask[4];
    G1VK_FastTexEnvOp env_op;
    uint64_t last_used;
} G1VK_VkPipelineCacheEntry;

typedef struct G1VK_VkWindowSurface {
    VkSurfaceKHR surface;
    uint32_t platform;
    uint32_t width;
    uint32_t height;
    bool present_supported;
    VkSwapchainKHR swapchain;
    VkFormat image_format;
    VkColorSpaceKHR color_space;
    VkExtent2D extent;
    VkImage *images;
    VkImageView *image_views;
    VkRenderPass render_pass;
    VkFramebuffer *framebuffers;
    uint8_t *image_present_ready;
    VkImageLayout *image_layouts;
    uint32_t image_count;
    VkSemaphore image_available;
    VkSemaphore render_finished;
    uint32_t last_image_index;
    bool swapchain_ready;
    bool direct_clear_pending;
    GLfloat direct_clear_color[4];
    bool direct_render_clear_valid;
    GLfloat direct_render_clear_color[4];
    uint32_t direct_frame_draw_count;
    bool direct_gpu_draw_pending;
    G1VK_GpuBuffer present_upload;
    /* Fast CPU-framebuffer fallback presentation.  When the logical GLES
     * framebuffer is 320x240 but the host swapchain is 2K/4K-sized, converting
     * and uploading a fully scaled swapchain image costs tens of milliseconds.
     * Keep the logical framebuffer as a reusable Vulkan texture and let the GPU
     * scale it during presentation.
     */
    struct G1VK_Texture *present_fb_texture;
    uint8_t *present_fb_pixels;
    uint32_t present_fb_width;
    uint32_t present_fb_height;
    bool present_fb_needs_upload;
    G1VK_GpuBuffer present_quad_vertices;
    G1VK_GpuBuffer present_quad_indices;
    VkPipelineLayout simple_pipeline_layout;
    VkPipeline simple_pipeline;
    VkFormat simple_pipeline_format;
    VkPrimitiveTopology simple_pipeline_topology;
    bool simple_pipeline_blend_enable;
    GLenum simple_pipeline_blend_src;
    GLenum simple_pipeline_blend_dst;
    GLboolean simple_pipeline_color_mask[4];
    VkPipelineLayout textured_pipeline_layout;
    VkPipeline textured_pipeline;
    VkFormat textured_pipeline_format;
    VkPrimitiveTopology textured_pipeline_topology;
    bool textured_pipeline_blend_enable;
    GLenum textured_pipeline_blend_src;
    GLenum textured_pipeline_blend_dst;
    GLboolean textured_pipeline_color_mask[4];
    G1VK_FastTexEnvOp textured_pipeline_env_op;
    G1VK_VkPipelineCacheEntry pipeline_cache[G1VK_PIPELINE_CACHE_SIZE];
    uint64_t pipeline_cache_clock;
} G1VK_VkWindowSurface;

typedef struct G1VK_Buffer {
    GLuint name;
    bool alive;
    GLenum last_target;
    GLenum usage;
    GLsizeiptr size;
    uint8_t *shadow;
    G1VK_GpuBuffer gpu;
} G1VK_Buffer;

typedef struct G1VK_Array {
    bool enabled;
    GLint size;
    GLenum type;
    GLsizei stride;
    const GLvoid *pointer;
    GLuint buffer_binding;
} G1VK_Array;

typedef struct G1VK_GpuTexture {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkSampler sampler;
    VkDescriptorSet descriptor_set;
    uint64_t content_hash;
    uint64_t content_bytes;
    uint64_t shadow_update_serial;
    uint32_t width;
    uint32_t height;
    uint32_t mip_levels;
    VkFormat format;
    GLenum min_filter;
    GLenum mag_filter;
    GLenum wrap_s;
    GLenum wrap_t;
    bool valid;
} G1VK_GpuTexture;

typedef struct G1VK_TextureLevel {
    bool defined;
    GLsizei width;
    GLsizei height;
    GLenum internal_format;
    GLenum format;
    GLenum type;
    size_t bytes;
    uint8_t *pixels;
    /* Dirty rectangle in level texel coordinates.  This is used by the Vulkan
     * upload path to avoid re-uploading full 512x512 feedback/title textures
     * when only the 320x240 logical framebuffer area was copied/updated.
     */
    bool dirty_valid;
    GLsizei dirty_x0;
    GLsizei dirty_y0;
    GLsizei dirty_x1;
    GLsizei dirty_y1;
    bool copy_cache_valid;
    GLint copy_x;
    GLint copy_y;
    GLsizei copy_width;
    GLsizei copy_height;
    GLenum copy_format;
} G1VK_TextureLevel;

typedef struct G1VK_Texture {
    GLuint name;
    bool alive;
    GLenum min_filter;
    GLenum mag_filter;
    GLenum wrap_s;
    GLenum wrap_t;
    bool generate_mipmap;
    bool gpu_dirty;
    /* Monotonic texture shadow-write serial. Used only by the WSI Vulkan
     * compositor to recognize per-frame video/background textures without
     * forcing the draw back through the CPU framebuffer path.
     */
    uint64_t shadow_update_serial;
    GLint crop_rect[4];
    G1VK_GpuTexture gpu;
    G1VK_TextureLevel levels[G1VK_MAX_TEXTURE_LEVELS];
} G1VK_Texture;

typedef struct G1VK_TextureUnit {
    GLuint bound_texture_2d;
    bool texture_2d_enabled;
    GLenum env_mode;
    GLfloat env_color[4];
    GLenum combine_rgb;
    GLenum combine_alpha;
    GLenum source_rgb[3];
    GLenum source_alpha[3];
    GLenum operand_rgb[3];
    GLenum operand_alpha[3];
    GLfloat rgb_scale;
    GLfloat alpha_scale;
    bool coord_replace;
} G1VK_TextureUnit;

typedef struct G1VK_Light {
    bool enabled;
    GLfloat ambient[4];
    GLfloat diffuse[4];
    GLfloat specular[4];
    GLfloat position[4];
    GLfloat spot_direction[3];
    GLfloat spot_exponent;
    GLfloat spot_cutoff;
    GLfloat constant_attenuation;
    GLfloat linear_attenuation;
    GLfloat quadratic_attenuation;
} G1VK_Light;

typedef struct G1VK_Material {
    GLfloat ambient[4];
    GLfloat diffuse[4];
    GLfloat specular[4];
    GLfloat emission[4];
    GLfloat shininess;
} G1VK_Material;

typedef struct G1VK_FogState {
    GLenum mode;
    GLfloat density;
    GLfloat start;
    GLfloat end;
    GLfloat color[4];
} G1VK_FogState;

typedef struct G1VK_ClipPlane {
    bool enabled;
    GLfloat equation[4];
} G1VK_ClipPlane;

typedef struct G1VK_MatrixStack {
    GLfloat data[G1VK_MATRIX_STACK_MAX][16];
    uint32_t depth;
} G1VK_MatrixStack;

typedef struct G1VK_Framebuffer {
    uint32_t width;
    uint32_t height;
    uint8_t *color_rgba8;
    GLfloat *depth;
    uint8_t *stencil;
    bool owns_storage;
    bool dirty_valid;
    uint32_t dirty_x0;
    uint32_t dirty_y0;
    uint32_t dirty_x1;
    uint32_t dirty_y1;
} G1VK_Framebuffer;


typedef struct G1VK_Renderbuffer {
    GLuint name;
    bool alive;
    bool storage_defined;
    GLenum internal_format;
    uint32_t width;
    uint32_t height;
    uint8_t *color_rgba8;
    GLfloat *depth;
    uint8_t *stencil;
} G1VK_Renderbuffer;

typedef struct G1VK_FramebufferObject {
    GLuint name;
    bool alive;
    GLuint color_texture;
    GLint color_texture_level;
    GLuint color_renderbuffer;
    GLuint depth_renderbuffer;
    GLuint stencil_renderbuffer;
    G1VK_Framebuffer fb;
    bool fb_valid;
} G1VK_FramebufferObject;

typedef struct G1VK_StageVertex {
    GLfloat position[4];
    GLfloat color[4];
    GLfloat normal[3];
    GLfloat texcoord[G1VK_MAX_TEXTURE_UNITS][4];
    GLfloat point_size;
} G1VK_StageVertex;

typedef struct G1VK_StagedDraw {
    uint64_t serial;
    GLenum original_mode;
    GLenum lowered_mode;
    uint32_t vertex_count;
    uint32_t index_count;
    bool indexed;
    size_t vertex_bytes;
    size_t index_bytes;
} G1VK_StagedDraw;

typedef struct G1VK_VkQueuedDraw {
    GLenum lowered_mode;
    uint32_t first_index;
    uint32_t index_count;
    bool textured;
    GLuint texture_name;
    bool blend_enable;
    GLenum blend_src;
    GLenum blend_dst;
    GLboolean color_mask[4];
    GLint viewport[4];
    bool scissor_enable;
    GLint scissor[4];
    bool alpha_test_approx;
    G1VK_FastTexEnvOp texture_env_op;
} G1VK_VkQueuedDraw;

typedef struct G1VK_Context {
    GLenum errors[G1VK_ERR_QUEUE_MAX];
    uint32_t error_head;
    uint32_t error_count;

    G1VK_VkDispatch vk;
    VkDescriptorSetLayout texture_set_layout;
    VkDescriptorPool texture_descriptor_pool;

    G1VK_Framebuffer *draw_framebuffer;
    G1VK_Framebuffer *read_framebuffer;
    G1VK_Framebuffer *default_draw_framebuffer;
    G1VK_Framebuffer *default_read_framebuffer;
    G1VK_VkWindowSurface *draw_window_surface;

    G1VK_Buffer **buffers;
    uint32_t buffer_capacity;
    GLuint next_buffer_name;
    GLuint bound_array_buffer;
    GLuint bound_element_array_buffer;

    G1VK_Texture **textures;
    uint32_t texture_capacity;
    GLuint next_texture_name;
    uint64_t texture_shadow_update_serial;
    uint64_t last_presented_texture_shadow_serial;

    G1VK_FramebufferObject **framebuffer_objects;
    uint32_t framebuffer_capacity;
    GLuint next_framebuffer_name;
    GLuint bound_framebuffer;
    G1VK_Renderbuffer **renderbuffers;
    uint32_t renderbuffer_capacity;
    GLuint next_renderbuffer_name;
    GLuint bound_renderbuffer;
    G1VK_TextureUnit texture_units[G1VK_MAX_TEXTURE_UNITS];
    uint32_t active_texture;

    G1VK_Array vertex_array;
    G1VK_Array normal_array;
    G1VK_Array color_array;
    G1VK_Array point_size_array;
    G1VK_Array texcoord_array[G1VK_MAX_TEXTURE_UNITS];
    uint32_t active_client_texture;

    GLbitfield enabled_caps;
    GLfloat clear_color[4];
    GLfloat clear_depth;
    GLint clear_stencil;
    GLint viewport[4];
    GLint scissor[4];
    GLboolean color_mask[4];
    GLboolean depth_mask;
    GLenum depth_func;
    GLfloat depth_range_near;
    GLfloat depth_range_far;
    GLenum stencil_func;
    GLint stencil_ref;
    GLuint stencil_value_mask;
    GLuint stencil_write_mask;
    GLenum stencil_fail_op;
    GLenum stencil_depth_fail_op;
    GLenum stencil_depth_pass_op;
    GLfloat polygon_offset_factor;
    GLfloat polygon_offset_units;
    GLenum blend_src;
    GLenum blend_dst;
    GLenum cull_face;
    GLenum front_face;
    GLenum shade_model;
    GLenum alpha_func;
    GLfloat alpha_ref;
    GLint unpack_alignment;
    GLint pack_alignment;
    GLfloat current_color[4];
    GLfloat current_normal[3];
    GLfloat current_texcoord[G1VK_MAX_TEXTURE_UNITS][4];
    GLfloat point_size;
    GLfloat line_width;
    GLfloat point_distance_attenuation[3];
    GLfloat point_size_min;
    GLfloat point_size_max;
    GLfloat point_fade_threshold_size;
    GLfloat sample_coverage_value;
    GLboolean sample_coverage_invert;
    GLenum logic_op_mode;
    GLenum hint_perspective_correction;
    GLenum hint_point_smooth;
    GLenum hint_line_smooth;
    GLenum hint_fog;
    GLenum hint_generate_mipmap;
    G1VK_Light lights[G1VK_MAX_LIGHTS];
    G1VK_Material material_front;
    G1VK_Material material_back;
    GLfloat light_model_ambient[4];
    bool light_model_two_side;
    G1VK_FogState fog;
    G1VK_ClipPlane clip_planes[G1VK_MAX_CLIP_PLANES];

    GLenum matrix_mode;
    G1VK_MatrixStack modelview;
    G1VK_MatrixStack projection;
    G1VK_MatrixStack texture[G1VK_MAX_TEXTURE_UNITS];

    G1VK_GpuBuffer transient_vertices;
    G1VK_GpuBuffer transient_indices;
    G1VK_GpuBuffer vk_frame_vertices_gpu;
    G1VK_GpuBuffer vk_frame_indices_gpu;
    G1VK_GpuBuffer texture_upload_staging;
    G1VK_StageVertex *vk_frame_vertices;
    uint32_t vk_frame_vertex_count;
    uint32_t vk_frame_vertex_capacity;
    uint32_t *vk_frame_indices;
    uint32_t vk_frame_index_count;
    uint32_t vk_frame_index_capacity;
    G1VK_VkQueuedDraw *vk_frame_draws;
    uint32_t vk_frame_draw_count;
    uint32_t vk_frame_draw_capacity;
    bool vk_frame_cpu_fallback;
    bool disable_cpu_fallbacks;
    char vk_last_fastpath_skip_reason[96];
    uint64_t unimplemented_warning_count;
    uint64_t vk_fastpath_queued_draws;
    uint64_t vk_fastpath_fallback_draws;
    uint64_t vk_fastpath_presented_frames;
    uint64_t vk_fastpath_fallback_frames;
    uint64_t vk_fastpath_alpha_approx_draws;
    G1VK_StagedDraw last_draw;
    uint64_t draw_calls;
    uint64_t staged_client_bytes;
    bool log_draws;
    bool profile_enabled;
    bool profile_events;
    uint32_t profile_interval;
    uint64_t profile_fps_begin_ns;
    uint64_t profile_fps_frame_no;
    G1VK_ProfileStats profile;
} G1VK_Context;

G1VK_EXPORT G1VK_Context *g1vk_context_create(void);
G1VK_EXPORT void g1vk_context_make_current(G1VK_Context *ctx);
G1VK_EXPORT G1VK_Context *g1vk_context_current(void);
G1VK_EXPORT void g1vk_context_set_framebuffers(G1VK_Context *ctx, G1VK_Framebuffer *draw, G1VK_Framebuffer *read);
G1VK_EXPORT void g1vk_context_set_window_surface(G1VK_Context *ctx, G1VK_VkWindowSurface *surface);
void g1vk_context_note_draw(G1VK_Context *ctx);
G1VK_EXPORT void g1vk_context_set_default_size(G1VK_Context *ctx, uint32_t width, uint32_t height);

G1VK_EXPORT uint64_t g1vk_profile_now_ns(void);
G1VK_EXPORT void g1vk_profile_context_init(G1VK_Context *ctx);
G1VK_EXPORT void g1vk_profile_add_ns(G1VK_Context *ctx, uint64_t *field, uint64_t begin_ns);
G1VK_EXPORT void g1vk_profile_count_fastpath_skip(G1VK_Context *ctx, const char *reason);
G1VK_EXPORT void g1vk_profile_note_gpu_queued_draw(G1VK_Context *ctx, uint32_t vertices, uint32_t indices);
G1VK_EXPORT void g1vk_profile_note_cpu_fallback_draw(G1VK_Context *ctx, uint32_t vertices, uint32_t indices);
G1VK_EXPORT void g1vk_profile_note_draw_call(G1VK_Context *ctx, bool elements, uint32_t vertices, uint32_t indices);
G1VK_EXPORT void g1vk_profile_note_gpu_upload(G1VK_Context *ctx, size_t bytes);
G1VK_EXPORT void g1vk_profile_note_texture_shadow_upload(G1VK_Context *ctx, size_t bytes, uint64_t ns);
G1VK_EXPORT void g1vk_profile_note_texture_gpu_upload(G1VK_Context *ctx, size_t bytes, uint64_t ns);
G1VK_EXPORT void g1vk_profile_note_framebuffer_copy(G1VK_Context *ctx, uint32_t pixels, size_t bytes);
G1VK_EXPORT void g1vk_profile_frame_end(G1VK_Context *ctx);
G1VK_EXPORT void g1vk_profile_flush(G1VK_Context *ctx, const char *why);
G1VK_EXPORT bool g1vk_cpu_fallbacks_disabled(const G1VK_Context *ctx);
G1VK_EXPORT const char *g1vk_last_fastpath_skip_reason(const G1VK_Context *ctx);
G1VK_EXPORT void g1vk_warn_unimplemented_cpu_fallback(G1VK_Context *ctx, const char *where, const char *reason);

G1VK_Context *g1vk_get_context(void);
G1VK_Context *g1vk_peek_context(void);
G1VK_EXPORT void g1vk_destroy_context(G1VK_Context *ctx);
void g1vk_set_error(G1VK_Context *ctx, GLenum error);

G1VK_EXPORT bool g1vk_framebuffer_alloc(G1VK_Framebuffer *fb, uint32_t width, uint32_t height);
G1VK_EXPORT void g1vk_framebuffer_free(G1VK_Framebuffer *fb);
G1VK_EXPORT void g1vk_framebuffer_mark_dirty_rect(G1VK_Framebuffer *fb, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1);
G1VK_EXPORT void g1vk_framebuffer_mark_dirty_all(G1VK_Framebuffer *fb);
G1VK_EXPORT void g1vk_framebuffer_reset_dirty(G1VK_Framebuffer *fb);
void g1vk_framebuffer_clear(G1VK_Context *ctx, G1VK_Framebuffer *fb, GLbitfield mask);

bool g1vk_vk_init(G1VK_Context *ctx);
bool g1vk_vk_init_for_native(G1VK_Context *ctx, const G1VK_NativeWindow *native);
void g1vk_vk_shutdown(G1VK_Context *ctx);
bool g1vk_vk_backend_ready(G1VK_Context *ctx);
bool g1vk_vk_create_window_surface(G1VK_Context *ctx, const G1VK_NativeWindow *native, G1VK_VkWindowSurface *out);
void g1vk_vk_destroy_window_surface(G1VK_Context *ctx, G1VK_VkWindowSurface *surface);
bool g1vk_vk_window_surface_ensure_swapchain(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, uint32_t width, uint32_t height);
bool g1vk_vk_window_surface_present(G1VK_Context *ctx, G1VK_VkWindowSurface *surface);
bool g1vk_vk_window_surface_present_framebuffer(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, const G1VK_Framebuffer *fb);
bool g1vk_vk_window_surface_present_clear(G1VK_Context *ctx, G1VK_VkWindowSurface *surface, const GLfloat color[4]);
bool g1vk_vk_window_surface_present_simple_draw(G1VK_Context *ctx, G1VK_VkWindowSurface *surface);
bool g1vk_vk_window_surface_present_queued_draws(G1VK_Context *ctx, G1VK_VkWindowSurface *surface);
void g1vk_vk_window_surface_set_clear(G1VK_VkWindowSurface *surface, const GLfloat color[4]);
G1VK_EXPORT void g1vk_vk_frame_reset(G1VK_Context *ctx);
G1VK_EXPORT bool g1vk_vk_frame_append_draw(G1VK_Context *ctx, GLenum lowered_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count);
G1VK_EXPORT bool g1vk_vk_frame_append_pretransformed_draw(G1VK_Context *ctx, GLenum lowered_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count);
void g1vk_vk_window_surface_note_cpu_fallback(G1VK_VkWindowSurface *surface);
bool g1vk_vk_begin_oneshot(G1VK_Context *ctx);
bool g1vk_vk_submit_oneshot(G1VK_Context *ctx);
bool g1vk_gpu_buffer_upload(G1VK_Context *ctx, G1VK_GpuBuffer *dst, VkFlags usage, const void *data, size_t size);
void g1vk_gpu_buffer_destroy(G1VK_Context *ctx, G1VK_GpuBuffer *buf);

G1VK_Buffer *g1vk_buffer_lookup(G1VK_Context *ctx, GLuint name);
G1VK_Buffer *g1vk_buffer_lookup_live(G1VK_Context *ctx, GLuint name);
G1VK_Buffer *g1vk_bound_buffer(G1VK_Context *ctx, GLenum target);
const void *g1vk_resolve_array_pointer(G1VK_Context *ctx, const G1VK_Array *array, GLint first, GLsizei count, size_t *available);


G1VK_FramebufferObject *g1vk_framebuffer_lookup(G1VK_Context *ctx, GLuint name);
G1VK_FramebufferObject *g1vk_framebuffer_lookup_live(G1VK_Context *ctx, GLuint name);
G1VK_Renderbuffer *g1vk_renderbuffer_lookup(G1VK_Context *ctx, GLuint name);
G1VK_Renderbuffer *g1vk_renderbuffer_lookup_live(G1VK_Context *ctx, GLuint name);
void g1vk_fbo_update_binding(G1VK_Context *ctx);
bool g1vk_fbo_bound_complete(G1VK_Context *ctx);
void g1vk_fbo_mark_bound_attachments_dirty(G1VK_Context *ctx);
void g1vk_fbo_texture_changed(G1VK_Context *ctx, GLuint texture);
void g1vk_fbo_texture_deleted(G1VK_Context *ctx, GLuint texture);
void g1vk_fbo_destroy_context_objects(G1VK_Context *ctx);

G1VK_Texture *g1vk_texture_lookup(G1VK_Context *ctx, GLuint name);

G1VK_FramebufferObject *g1vk_framebuffer_lookup(G1VK_Context *ctx, GLuint name);
G1VK_FramebufferObject *g1vk_framebuffer_lookup_live(G1VK_Context *ctx, GLuint name);
G1VK_Renderbuffer *g1vk_renderbuffer_lookup(G1VK_Context *ctx, GLuint name);
G1VK_Renderbuffer *g1vk_renderbuffer_lookup_live(G1VK_Context *ctx, GLuint name);
void g1vk_fbo_update_binding(G1VK_Context *ctx);
bool g1vk_fbo_bound_complete(G1VK_Context *ctx);
void g1vk_fbo_mark_bound_attachments_dirty(G1VK_Context *ctx);
void g1vk_fbo_texture_changed(G1VK_Context *ctx, GLuint texture);
void g1vk_fbo_texture_deleted(G1VK_Context *ctx, GLuint texture);
void g1vk_fbo_destroy_context_objects(G1VK_Context *ctx);

G1VK_Texture *g1vk_texture_lookup_live(G1VK_Context *ctx, GLuint name);
G1VK_EXPORT G1VK_Texture *g1vk_texture_lookup_bound_2d(G1VK_Context *ctx, GLuint name);
G1VK_EXPORT G1VK_Texture *g1vk_bound_texture_2d(G1VK_Context *ctx);
void g1vk_texture_destroy_contents(G1VK_Texture *tex);
void g1vk_texture_mark_dirty(G1VK_Texture *tex);
void g1vk_texture_mark_level_dirty_rect(G1VK_Texture *tex, GLint level, GLsizei x0, GLsizei y0, GLsizei x1, GLsizei y1);
void g1vk_vk_texture_destroy(G1VK_Context *ctx, G1VK_Texture *tex);
bool g1vk_vk_texture_ensure(G1VK_Context *ctx, G1VK_Texture *tex);
bool g1vk_texture_generate_mipmap(G1VK_Texture *tex);
void g1vk_recompute_texture_enable_mask(G1VK_Context *ctx);

bool g1vk_valid_array_type(GLenum type);
size_t g1vk_type_size(GLenum type);
bool g1vk_validate_draw_mode(GLenum mode);
bool g1vk_validate_index_type(GLenum type);
bool g1vk_validate_compare_func(GLenum func);
bool g1vk_validate_stencil_op(GLenum op);
bool g1vk_validate_blend_factor(GLenum factor, bool source);
const char *g1vk_enum_name(GLenum value);

bool g1vk_stage_draw_arrays(G1VK_Context *ctx, GLenum mode, GLint first, GLsizei count);
bool g1vk_stage_draw_elements(G1VK_Context *ctx, GLenum mode, GLsizei count, GLenum type, const GLvoid *indices);
void g1vk_raster_draw(G1VK_Context *ctx, GLenum lowered_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count);
void g1vk_raster_draw_texture_rect(G1VK_Context *ctx, GLfloat x, GLfloat y, GLfloat z, GLfloat width, GLfloat height);

void g1vk_matrix_identity(GLfloat m[16]);
void g1vk_matrix_multiply(GLfloat out[16], const GLfloat a[16], const GLfloat b[16]);
void g1vk_matrix_translate(GLfloat out[16], GLfloat x, GLfloat y, GLfloat z);
void g1vk_matrix_scale(GLfloat out[16], GLfloat x, GLfloat y, GLfloat z);
void g1vk_matrix_rotate(GLfloat out[16], GLfloat angle_deg, GLfloat x, GLfloat y, GLfloat z);
void g1vk_matrix_ortho(GLfloat out[16], GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat z_near, GLfloat z_far);
void g1vk_matrix_frustum(GLfloat out[16], GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat z_near, GLfloat z_far);
G1VK_MatrixStack *g1vk_current_matrix_stack(G1VK_Context *ctx);

void g1vk_draw_arrays_impl(G1VK_Context *ctx, GLenum mode, GLint first, GLsizei count);
void g1vk_draw_elements_impl(G1VK_Context *ctx, GLenum mode, GLsizei count, GLenum type, const GLvoid *indices);

#endif
