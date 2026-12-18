#!/usr/bin/env python3
"""Host-native tests of Android Vulkan swapchain preTransform (issue #108).

Compiles the real fs_vulkan_renderer.c with NDK Vulkan headers and mock
PFN_vk* hooks (via fs_vulkan_loader.h) to verify:
  - Swapchain preTransform selection and extent swapping for ROTATE_90/180/270/IDENTITY
  - Fallback to IDENTITY for unsupported exotic transforms
  - Video, subtitle, and blurred-background vertex push constants under pre-rotation
  - Exact physical-screen corner mapping and aspect ratio for ASPECT_FIT/ASPECT_FILL/FILL
  - Combined manual/auto rotation + swapchain pre-rotation
  - Offscreen snapshots (SCREEN & EFFECT_SUBTITLE_ORIGIN) stay in logical orientation
  - swapchain_needs_rebuild avoids infinite rebuild loops and detects 90<->270 flips and resizes

Run: python3 ijkmedia/wrapper/android/tests/test_vulkan_pretransform.py
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[4]
MEDIA = ROOT / "ijkmedia"
VULKAN_SRC = MEDIA / "ijksdl/android/vulkan/fs_vulkan_renderer.c"


HARNESS = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Pull in the real production implementation directly so we can inspect internal state
 * and hook every Vulkan entry point through the real fs_vulkan_loader.h function pointers. */
#include "ijksdl/android/vulkan/fs_vulkan_renderer.c"

/* Define every function pointer declared extern in fs_vulkan_loader.h */
PFN_vkAcquireNextImageKHR fs_vkAcquireNextImageKHR;
PFN_vkAllocateCommandBuffers fs_vkAllocateCommandBuffers;
PFN_vkAllocateDescriptorSets fs_vkAllocateDescriptorSets;
PFN_vkAllocateMemory fs_vkAllocateMemory;
PFN_vkBeginCommandBuffer fs_vkBeginCommandBuffer;
PFN_vkBindBufferMemory fs_vkBindBufferMemory;
PFN_vkBindImageMemory fs_vkBindImageMemory;
PFN_vkCmdBeginRenderPass fs_vkCmdBeginRenderPass;
PFN_vkCmdBindDescriptorSets fs_vkCmdBindDescriptorSets;
PFN_vkCmdBindPipeline fs_vkCmdBindPipeline;
PFN_vkCmdBindVertexBuffers fs_vkCmdBindVertexBuffers;
PFN_vkCmdCopyBufferToImage fs_vkCmdCopyBufferToImage;
PFN_vkCmdCopyImageToBuffer fs_vkCmdCopyImageToBuffer;
PFN_vkCmdDraw fs_vkCmdDraw;
PFN_vkCmdEndRenderPass fs_vkCmdEndRenderPass;
PFN_vkCmdPipelineBarrier fs_vkCmdPipelineBarrier;
PFN_vkCmdPushConstants fs_vkCmdPushConstants;
PFN_vkCmdSetScissor fs_vkCmdSetScissor;
PFN_vkCmdSetViewport fs_vkCmdSetViewport;
PFN_vkCreateAndroidSurfaceKHR fs_vkCreateAndroidSurfaceKHR;
PFN_vkCreateBuffer fs_vkCreateBuffer;
PFN_vkCreateCommandPool fs_vkCreateCommandPool;
PFN_vkCreateDescriptorPool fs_vkCreateDescriptorPool;
PFN_vkCreateDescriptorSetLayout fs_vkCreateDescriptorSetLayout;
PFN_vkCreateDevice fs_vkCreateDevice;
PFN_vkCreateFence fs_vkCreateFence;
PFN_vkCreateFramebuffer fs_vkCreateFramebuffer;
PFN_vkCreateGraphicsPipelines fs_vkCreateGraphicsPipelines;
PFN_vkCreateImage fs_vkCreateImage;
PFN_vkCreateImageView fs_vkCreateImageView;
PFN_vkCreateInstance fs_vkCreateInstance;
PFN_vkCreatePipelineLayout fs_vkCreatePipelineLayout;
PFN_vkCreateRenderPass fs_vkCreateRenderPass;
PFN_vkCreateSampler fs_vkCreateSampler;
PFN_vkCreateSemaphore fs_vkCreateSemaphore;
PFN_vkCreateShaderModule fs_vkCreateShaderModule;
PFN_vkCreateSwapchainKHR fs_vkCreateSwapchainKHR;
PFN_vkDestroyBuffer fs_vkDestroyBuffer;
PFN_vkDestroyCommandPool fs_vkDestroyCommandPool;
PFN_vkDestroyDescriptorPool fs_vkDestroyDescriptorPool;
PFN_vkDestroyDescriptorSetLayout fs_vkDestroyDescriptorSetLayout;
PFN_vkDestroyDevice fs_vkDestroyDevice;
PFN_vkDestroyFence fs_vkDestroyFence;
PFN_vkDestroyFramebuffer fs_vkDestroyFramebuffer;
PFN_vkDestroyImage fs_vkDestroyImage;
PFN_vkDestroyImageView fs_vkDestroyImageView;
PFN_vkDestroyInstance fs_vkDestroyInstance;
PFN_vkDestroyPipeline fs_vkDestroyPipeline;
PFN_vkDestroyPipelineLayout fs_vkDestroyPipelineLayout;
PFN_vkDestroyRenderPass fs_vkDestroyRenderPass;
PFN_vkDestroySampler fs_vkDestroySampler;
PFN_vkDestroySemaphore fs_vkDestroySemaphore;
PFN_vkDestroyShaderModule fs_vkDestroyShaderModule;
PFN_vkDestroySurfaceKHR fs_vkDestroySurfaceKHR;
PFN_vkDestroySwapchainKHR fs_vkDestroySwapchainKHR;
PFN_vkDeviceWaitIdle fs_vkDeviceWaitIdle;
PFN_vkEndCommandBuffer fs_vkEndCommandBuffer;
PFN_vkEnumerateDeviceExtensionProperties fs_vkEnumerateDeviceExtensionProperties;
PFN_vkEnumeratePhysicalDevices fs_vkEnumeratePhysicalDevices;
PFN_vkFreeDescriptorSets fs_vkFreeDescriptorSets;
PFN_vkFreeMemory fs_vkFreeMemory;
PFN_vkGetBufferMemoryRequirements fs_vkGetBufferMemoryRequirements;
PFN_vkGetDeviceProcAddr fs_vkGetDeviceProcAddr;
PFN_vkGetDeviceQueue fs_vkGetDeviceQueue;
PFN_vkGetImageMemoryRequirements fs_vkGetImageMemoryRequirements;
PFN_vkGetPhysicalDeviceMemoryProperties fs_vkGetPhysicalDeviceMemoryProperties;
PFN_vkGetPhysicalDeviceProperties fs_vkGetPhysicalDeviceProperties;
PFN_vkGetPhysicalDeviceQueueFamilyProperties fs_vkGetPhysicalDeviceQueueFamilyProperties;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR fs_vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
PFN_vkGetPhysicalDeviceSurfaceFormatsKHR fs_vkGetPhysicalDeviceSurfaceFormatsKHR;
PFN_vkGetSwapchainImagesKHR fs_vkGetSwapchainImagesKHR;
PFN_vkMapMemory fs_vkMapMemory;
PFN_vkQueuePresentKHR fs_vkQueuePresentKHR;
PFN_vkQueueSubmit fs_vkQueueSubmit;
PFN_vkQueueWaitIdle fs_vkQueueWaitIdle;
PFN_vkResetCommandBuffer fs_vkResetCommandBuffer;
PFN_vkResetDescriptorPool fs_vkResetDescriptorPool;
PFN_vkResetFences fs_vkResetFences;
PFN_vkUnmapMemory fs_vkUnmapMemory;
PFN_vkUpdateDescriptorSets fs_vkUpdateDescriptorSets;
PFN_vkWaitForFences fs_vkWaitForFences;

/* Minimal Android / FFmpeg / ImageReader stubs */
struct ANativeWindow {
    int width;
    int height;
};

int32_t ANativeWindow_getWidth(ANativeWindow *w) { return w ? w->width : 0; }
int32_t ANativeWindow_getHeight(ANativeWindow *w) { return w ? w->height : 0; }

SDL_AndroidImageReader *SDL_AndroidImageReader_create(int max_images) { (void)max_images; return NULL; }
void SDL_AndroidImageReader_destroy(SDL_AndroidImageReader *r) { (void)r; }
jobject SDL_AndroidImageReader_getSurface(JNIEnv *env, SDL_AndroidImageReader *r) { (void)env; (void)r; return NULL; }
int SDL_AndroidImageReader_acquireLatest(SDL_AndroidImageReader *r, void **ahb, int *w, int *h, int timeout_ms) {
    (void)r; (void)ahb; (void)w; (void)h; (void)timeout_ms; return -1;
}
void SDL_AndroidImageReader_releaseImage(SDL_AndroidImageReader *r) { (void)r; }

int av_mediacodec_release_buffer(AVMediaCodecBuffer *buf, int render) { (void)buf; (void)render; return 0; }

AVFrame *av_frame_alloc(void) { return calloc(1, sizeof(AVFrame)); }
void av_frame_free(AVFrame **frame) {
    if (!frame || !*frame) return;
    free((*frame)->data[0]);
    free((*frame)->data[1]);
    free((*frame)->data[2]);
    free(*frame);
    *frame = NULL;
}
void *av_malloc(size_t size) { return malloc(size); }
void av_free(void *ptr) { free(ptr); }
void av_image_copy_plane(uint8_t *dst, int dst_linesize, const uint8_t *src, int src_linesize,
                         int bytewidth, int height) {
    (void)dst; (void)dst_linesize; (void)src; (void)src_linesize; (void)bytewidth; (void)height;
}
int av_image_get_buffer_size(enum AVPixelFormat pix_fmt, int width, int height, int align) {
    (void)pix_fmt; (void)align; return width * height * 3;
}
int av_image_fill_arrays(uint8_t *dst_data[4], int dst_linesize[4], const uint8_t *src,
                         enum AVPixelFormat pix_fmt, int width, int height, int align) {
    (void)pix_fmt; (void)height; (void)align;
    dst_data[0] = (uint8_t *)src; dst_linesize[0] = width;
    dst_data[1] = (uint8_t *)src; dst_linesize[1] = width / 2;
    dst_data[2] = (uint8_t *)src; dst_linesize[2] = width / 2;
    return 0;
}
const AVPixFmtDescriptor *av_pix_fmt_desc_get(enum AVPixelFormat pix_fmt) { (void)pix_fmt; return NULL; }
struct SwsContext *sws_getCachedContext(struct SwsContext *ctx, int sw, int sh, enum AVPixelFormat sf,
                                        int dw, int dh, enum AVPixelFormat df, int flags,
                                        void *a, void *b, const double *c) {
    (void)ctx; (void)sw; (void)sh; (void)sf; (void)dw; (void)dh; (void)df; (void)flags; (void)a; (void)b; (void)c;
    return NULL;
}
int sws_scale(struct SwsContext *c, const uint8_t *const s[], const int ss[], int sy, int sh,
              uint8_t *const d[], const int ds[]) {
    (void)c; (void)s; (void)ss; (void)sy; (void)sh; (void)d; (void)ds; return 0;
}
void sws_freeContext(struct SwsContext *c) { (void)c; }

SDL_TextureOverlay *SDL_TextureOverlay_Retain(SDL_TextureOverlay *overlay) { return overlay; }
void SDL_TextureOverlay_Release(SDL_TextureOverlay **overlay) { if (overlay) *overlay = NULL; }

/* Mock Vulkan state & recorder */
typedef struct {
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkShaderStageFlags stage;
    float pc[12];
} RecordedDraw;

static VkSurfaceCapabilitiesKHR g_caps;
static VkSwapchainCreateInfoKHR g_last_swci;
static int g_swapchain_create_count = 0;
static VkViewport g_last_viewport;
static VkRect2D g_last_scissor;
static VkPipeline g_bound_pipeline = VK_NULL_HANDLE;
static RecordedDraw g_draws[16];
static int g_draw_count = 0;
static float g_last_vert_pc[12];
static VkPipelineLayout g_last_vert_layout = VK_NULL_HANDLE;
static uintptr_t g_next_handle = 0x1000;
static uint8_t *g_dummy_mem = NULL;
static size_t g_dummy_mem_cap = 0;

static uint64_t next_handle(void) { return (uint64_t)(g_next_handle += 0x10); }

static VkResult VKAPI_CALL mock_create_instance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out) {
    (void)ci; (void)a; *out = (VkInstance)(uintptr_t)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_instance(VkInstance i, const VkAllocationCallbacks *a) { (void)i; (void)a; }
static VkResult VKAPI_CALL mock_enum_pd(VkInstance i, uint32_t *c, VkPhysicalDevice *pds) {
    (void)i;
    if (!pds) { *c = 1; return VK_SUCCESS; }
    if (*c > 0) pds[0] = (VkPhysicalDevice)(uintptr_t)0x2000;
    *c = 1;
    return VK_SUCCESS;
}
static void VKAPI_CALL mock_get_qf(VkPhysicalDevice pd, uint32_t *c, VkQueueFamilyProperties *p) {
    (void)pd;
    if (!p) { *c = 1; return; }
    memset(p, 0, sizeof(*p));
    p[0].queueFlags = VK_QUEUE_GRAPHICS_BIT;
    p[0].queueCount = 1;
    *c = 1;
}
static void VKAPI_CALL mock_get_pd_props(VkPhysicalDevice pd, VkPhysicalDeviceProperties *p) {
    (void)pd; memset(p, 0, sizeof(*p)); p->apiVersion = VK_API_VERSION_1_1;
}
static VkResult VKAPI_CALL mock_enum_dev_exts(VkPhysicalDevice pd, const char *l, uint32_t *c, VkExtensionProperties *p) {
    (void)pd; (void)l; (void)p; *c = 0; return VK_SUCCESS;
}
static VkResult VKAPI_CALL mock_create_device(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *a, VkDevice *out) {
    (void)pd; (void)ci; (void)a; *out = (VkDevice)(uintptr_t)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_device(VkDevice d, const VkAllocationCallbacks *a) { (void)d; (void)a; }
static void VKAPI_CALL mock_get_dev_queue(VkDevice d, uint32_t qf, uint32_t qi, VkQueue *q) {
    (void)d; (void)qf; (void)qi; *q = (VkQueue)(uintptr_t)0x3000;
}
static PFN_vkVoidFunction VKAPI_CALL mock_get_dev_proc(VkDevice d, const char *n) { (void)d; (void)n; return NULL; }
static void VKAPI_CALL mock_get_mem_props(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties *mp) {
    (void)pd; memset(mp, 0, sizeof(*mp));
    mp->memoryTypeCount = 1;
    mp->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}
static VkResult VKAPI_CALL mock_create_buffer(VkDevice d, const VkBufferCreateInfo *ci, const VkAllocationCallbacks *a, VkBuffer *out) {
    (void)d; (void)ci; (void)a; *out = (VkBuffer)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_buffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a) { (void)d; (void)b; (void)a; }
static void VKAPI_CALL mock_get_buf_req(VkDevice d, VkBuffer b, VkMemoryRequirements *req) {
    (void)d; (void)b; req->size = 256; req->alignment = 16; req->memoryTypeBits = 1;
}
static VkResult VKAPI_CALL mock_alloc_mem(VkDevice d, const VkMemoryAllocateInfo *ai, const VkAllocationCallbacks *a, VkDeviceMemory *out) {
    (void)d; (void)ai; (void)a; *out = (VkDeviceMemory)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_free_mem(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a) { (void)d; (void)m; (void)a; }
static VkResult VKAPI_CALL mock_bind_buf(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) { (void)d; (void)b; (void)m; (void)o; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_map_mem(VkDevice d, VkDeviceMemory m, VkDeviceSize o, VkDeviceSize s, VkMemoryMapFlags f, void **p) {
    (void)d; (void)m; (void)o; (void)f;
    size_t need = (size_t)s + 64;
    if (need > g_dummy_mem_cap) {
        free(g_dummy_mem);
        g_dummy_mem = calloc(1, need);
        assert(g_dummy_mem);
        g_dummy_mem_cap = need;
    }
    *p = g_dummy_mem;
    return VK_SUCCESS;
}
static void VKAPI_CALL mock_unmap_mem(VkDevice d, VkDeviceMemory m) { (void)d; (void)m; }
static VkResult VKAPI_CALL mock_create_sampler(VkDevice d, const VkSamplerCreateInfo *ci, const VkAllocationCallbacks *a, VkSampler *out) {
    (void)d; (void)ci; (void)a; *out = (VkSampler)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_sampler(VkDevice d, VkSampler s, const VkAllocationCallbacks *a) { (void)d; (void)s; (void)a; }
static VkResult VKAPI_CALL mock_create_dsl(VkDevice d, const VkDescriptorSetLayoutCreateInfo *ci, const VkAllocationCallbacks *a, VkDescriptorSetLayout *out) {
    (void)d; (void)ci; (void)a; *out = (VkDescriptorSetLayout)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_dsl(VkDevice d, VkDescriptorSetLayout l, const VkAllocationCallbacks *a) { (void)d; (void)l; (void)a; }
static VkResult VKAPI_CALL mock_create_dp(VkDevice d, const VkDescriptorPoolCreateInfo *ci, const VkAllocationCallbacks *a, VkDescriptorPool *out) {
    (void)d; (void)ci; (void)a; *out = (VkDescriptorPool)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_dp(VkDevice d, VkDescriptorPool p, const VkAllocationCallbacks *a) { (void)d; (void)p; (void)a; }
static VkResult VKAPI_CALL mock_reset_dp(VkDevice d, VkDescriptorPool p, VkDescriptorPoolResetFlags f) { (void)d; (void)p; (void)f; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_alloc_ds(VkDevice d, const VkDescriptorSetAllocateInfo *ai, VkDescriptorSet *out) {
    (void)d;
    for (uint32_t i = 0; i < ai->descriptorSetCount; i++) out[i] = (VkDescriptorSet)next_handle();
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL mock_free_ds(VkDevice d, VkDescriptorPool p, uint32_t c, const VkDescriptorSet *s) { (void)d; (void)p; (void)c; (void)s; return VK_SUCCESS; }
static void VKAPI_CALL mock_update_ds(VkDevice d, uint32_t wc, const VkWriteDescriptorSet *w, uint32_t cc, const VkCopyDescriptorSet *c) {
    (void)d; (void)wc; (void)w; (void)cc; (void)c;
}
static VkResult VKAPI_CALL mock_create_cp(VkDevice d, const VkCommandPoolCreateInfo *ci, const VkAllocationCallbacks *a, VkCommandPool *out) {
    (void)d; (void)ci; (void)a; *out = (VkCommandPool)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_cp(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a) { (void)d; (void)p; (void)a; }
static VkResult VKAPI_CALL mock_alloc_cb(VkDevice d, const VkCommandBufferAllocateInfo *ai, VkCommandBuffer *out) {
    (void)d; (void)ai; *out = (VkCommandBuffer)(uintptr_t)next_handle(); return VK_SUCCESS;
}
static VkResult VKAPI_CALL mock_reset_cb(VkCommandBuffer cb, VkCommandBufferResetFlags f) { (void)cb; (void)f; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_begin_cb(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi) { (void)cb; (void)bi; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_end_cb(VkCommandBuffer cb) { (void)cb; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_create_sem(VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a, VkSemaphore *out) {
    (void)d; (void)ci; (void)a; *out = (VkSemaphore)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_sem(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d; (void)s; (void)a; }
static VkResult VKAPI_CALL mock_create_fence(VkDevice d, const VkFenceCreateInfo *ci, const VkAllocationCallbacks *a, VkFence *out) {
    (void)d; (void)ci; (void)a; *out = (VkFence)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_fence(VkDevice d, VkFence f, const VkAllocationCallbacks *a) { (void)d; (void)f; (void)a; }
static VkResult VKAPI_CALL mock_wait_fences(VkDevice d, uint32_t c, const VkFence *f, VkBool32 all, uint64_t t) { (void)d; (void)c; (void)f; (void)all; (void)t; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_reset_fences(VkDevice d, uint32_t c, const VkFence *f) { (void)d; (void)c; (void)f; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_create_surface(VkInstance i, const VkAndroidSurfaceCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSurfaceKHR *out) {
    (void)i; (void)ci; (void)a; *out = (VkSurfaceKHR)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_surface(VkInstance i, VkSurfaceKHR s, const VkAllocationCallbacks *a) { (void)i; (void)s; (void)a; }
static VkResult VKAPI_CALL mock_get_surface_caps(VkPhysicalDevice pd, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *out) {
    (void)pd; (void)s; *out = g_caps; return VK_SUCCESS;
}
static VkResult VKAPI_CALL mock_get_surface_formats(VkPhysicalDevice pd, VkSurfaceKHR s, uint32_t *c, VkSurfaceFormatKHR *f) {
    (void)pd; (void)s;
    if (!f) { *c = 1; return VK_SUCCESS; }
    f[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    f[0].colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    *c = 1;
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL mock_create_swapchain(VkDevice d, const VkSwapchainCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSwapchainKHR *out) {
    (void)d; (void)a;
    g_last_swci = *ci;
    g_swapchain_create_count++;
    *out = (VkSwapchainKHR)next_handle();
    return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_swapchain(VkDevice d, VkSwapchainKHR s, const VkAllocationCallbacks *a) { (void)d; (void)s; (void)a; }
static VkResult VKAPI_CALL mock_get_sw_images(VkDevice d, VkSwapchainKHR s, uint32_t *c, VkImage *imgs) {
    (void)d; (void)s;
    if (!imgs) { *c = 2; return VK_SUCCESS; }
    for (uint32_t i = 0; i < *c; i++) imgs[i] = (VkImage)next_handle();
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL mock_create_image(VkDevice d, const VkImageCreateInfo *ci, const VkAllocationCallbacks *a, VkImage *out) {
    (void)d; (void)ci; (void)a; *out = (VkImage)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_image(VkDevice d, VkImage im, const VkAllocationCallbacks *a) { (void)d; (void)im; (void)a; }
static void VKAPI_CALL mock_get_img_req(VkDevice d, VkImage im, VkMemoryRequirements *req) {
    (void)d; (void)im; req->size = 256; req->alignment = 16; req->memoryTypeBits = 1;
}
static VkResult VKAPI_CALL mock_bind_img(VkDevice d, VkImage im, VkDeviceMemory m, VkDeviceSize o) { (void)d; (void)im; (void)m; (void)o; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_create_iv(VkDevice d, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *a, VkImageView *out) {
    (void)d; (void)ci; (void)a; *out = (VkImageView)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_iv(VkDevice d, VkImageView iv, const VkAllocationCallbacks *a) { (void)d; (void)iv; (void)a; }
static VkResult VKAPI_CALL mock_create_rp(VkDevice d, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *a, VkRenderPass *out) {
    (void)d; (void)ci; (void)a; *out = (VkRenderPass)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_rp(VkDevice d, VkRenderPass rp, const VkAllocationCallbacks *a) { (void)d; (void)rp; (void)a; }
static VkResult VKAPI_CALL mock_create_sm(VkDevice d, const VkShaderModuleCreateInfo *ci, const VkAllocationCallbacks *a, VkShaderModule *out) {
    (void)d; (void)ci; (void)a; *out = (VkShaderModule)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_sm(VkDevice d, VkShaderModule sm, const VkAllocationCallbacks *a) { (void)d; (void)sm; (void)a; }
static VkResult VKAPI_CALL mock_create_pl(VkDevice d, const VkPipelineLayoutCreateInfo *ci, const VkAllocationCallbacks *a, VkPipelineLayout *out) {
    (void)d; (void)ci; (void)a; *out = (VkPipelineLayout)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_pl(VkDevice d, VkPipelineLayout pl, const VkAllocationCallbacks *a) { (void)d; (void)pl; (void)a; }
static VkResult VKAPI_CALL mock_create_gp(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *a, VkPipeline *out) {
    (void)d; (void)c; (void)ci; (void)a;
    for (uint32_t i = 0; i < n; i++) out[i] = (VkPipeline)next_handle();
    return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_gp(VkDevice d, VkPipeline p, const VkAllocationCallbacks *a) { (void)d; (void)p; (void)a; }
static VkResult VKAPI_CALL mock_create_fb(VkDevice d, const VkFramebufferCreateInfo *ci, const VkAllocationCallbacks *a, VkFramebuffer *out) {
    (void)d; (void)ci; (void)a; *out = (VkFramebuffer)next_handle(); return VK_SUCCESS;
}
static void VKAPI_CALL mock_destroy_fb(VkDevice d, VkFramebuffer fb, const VkAllocationCallbacks *a) { (void)d; (void)fb; (void)a; }
static VkResult VKAPI_CALL mock_acquire(VkDevice d, VkSwapchainKHR s, uint64_t t, VkSemaphore sem, VkFence f, uint32_t *idx) {
    (void)d; (void)s; (void)t; (void)sem; (void)f; *idx = 0; return VK_SUCCESS;
}
static void VKAPI_CALL mock_begin_rp(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, VkSubpassContents c) { (void)cb; (void)bi; (void)c; }
static void VKAPI_CALL mock_end_rp(VkCommandBuffer cb) { (void)cb; }
static void VKAPI_CALL mock_set_vp(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkViewport *vps) {
    (void)cb; (void)first; if (count > 0) g_last_viewport = vps[0];
}
static void VKAPI_CALL mock_set_sc(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkRect2D *scs) {
    (void)cb; (void)first; if (count > 0) g_last_scissor = scs[0];
}
static void VKAPI_CALL mock_bind_pipe(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipeline p) {
    (void)cb; (void)bp; g_bound_pipeline = p;
}
static void VKAPI_CALL mock_bind_ds(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t f, uint32_t c, const VkDescriptorSet *ds, uint32_t dc, const uint32_t *doff) {
    (void)cb; (void)bp; (void)l; (void)f; (void)c; (void)ds; (void)dc; (void)doff;
}
static void VKAPI_CALL mock_bind_vb(VkCommandBuffer cb, uint32_t f, uint32_t c, const VkBuffer *b, const VkDeviceSize *o) {
    (void)cb; (void)f; (void)c; (void)b; (void)o;
}
static void VKAPI_CALL mock_push_const(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags stage, uint32_t offset, uint32_t size, const void *vals) {
    (void)cb;
    if ((stage & VK_SHADER_STAGE_VERTEX_BIT) && offset == 0 && size == sizeof(float) * 12) {
        memcpy(g_last_vert_pc, vals, sizeof(g_last_vert_pc));
        g_last_vert_layout = l;
    }
}
static void VKAPI_CALL mock_draw(VkCommandBuffer cb, uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi) {
    (void)cb; (void)vc; (void)ic; (void)fv; (void)fi;
    if (g_draw_count < 16) {
        g_draws[g_draw_count].pipeline = g_bound_pipeline;
        g_draws[g_draw_count].layout = g_last_vert_layout;
        memcpy(g_draws[g_draw_count].pc, g_last_vert_pc, sizeof(g_last_vert_pc));
        g_draw_count++;
    }
}
static void VKAPI_CALL mock_barrier(VkCommandBuffer cb, VkPipelineStageFlags s, VkPipelineStageFlags d, VkDependencyFlags df,
                                    uint32_t mc, const VkMemoryBarrier *mb, uint32_t bc, const VkBufferMemoryBarrier *bb,
                                    uint32_t ic, const VkImageMemoryBarrier *ib) {
    (void)cb; (void)s; (void)d; (void)df; (void)mc; (void)mb; (void)bc; (void)bb; (void)ic; (void)ib;
}
static void VKAPI_CALL mock_copy_b2i(VkCommandBuffer cb, VkBuffer b, VkImage i, VkImageLayout l, uint32_t rc, const VkBufferImageCopy *r) {
    (void)cb; (void)b; (void)i; (void)l; (void)rc; (void)r;
}
static void VKAPI_CALL mock_copy_i2b(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t rc, const VkBufferImageCopy *r) {
    (void)cb; (void)i; (void)l; (void)b; (void)rc; (void)r;
}
static VkResult VKAPI_CALL mock_submit(VkQueue q, uint32_t c, const VkSubmitInfo *si, VkFence f) { (void)q; (void)c; (void)si; (void)f; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_present(VkQueue q, const VkPresentInfoKHR *pi) { (void)q; (void)pi; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_dev_idle(VkDevice d) { (void)d; return VK_SUCCESS; }
static VkResult VKAPI_CALL mock_q_idle(VkQueue q) { (void)q; return VK_SUCCESS; }

int fs_vulkan_loader_init(void) {
    fs_vkCreateInstance = mock_create_instance;
    fs_vkDestroyInstance = mock_destroy_instance;
    fs_vkEnumeratePhysicalDevices = mock_enum_pd;
    fs_vkGetPhysicalDeviceQueueFamilyProperties = mock_get_qf;
    fs_vkGetPhysicalDeviceProperties = mock_get_pd_props;
    fs_vkEnumerateDeviceExtensionProperties = mock_enum_dev_exts;
    fs_vkCreateDevice = mock_create_device;
    fs_vkDestroyDevice = mock_destroy_device;
    fs_vkGetDeviceQueue = mock_get_dev_queue;
    fs_vkGetDeviceProcAddr = mock_get_dev_proc;
    fs_vkGetPhysicalDeviceMemoryProperties = mock_get_mem_props;
    fs_vkCreateBuffer = mock_create_buffer;
    fs_vkDestroyBuffer = mock_destroy_buffer;
    fs_vkGetBufferMemoryRequirements = mock_get_buf_req;
    fs_vkAllocateMemory = mock_alloc_mem;
    fs_vkFreeMemory = mock_free_mem;
    fs_vkBindBufferMemory = mock_bind_buf;
    fs_vkMapMemory = mock_map_mem;
    fs_vkUnmapMemory = mock_unmap_mem;
    fs_vkCreateSampler = mock_create_sampler;
    fs_vkDestroySampler = mock_destroy_sampler;
    fs_vkCreateDescriptorSetLayout = mock_create_dsl;
    fs_vkDestroyDescriptorSetLayout = mock_destroy_dsl;
    fs_vkCreateDescriptorPool = mock_create_dp;
    fs_vkDestroyDescriptorPool = mock_destroy_dp;
    fs_vkResetDescriptorPool = mock_reset_dp;
    fs_vkAllocateDescriptorSets = mock_alloc_ds;
    fs_vkFreeDescriptorSets = mock_free_ds;
    fs_vkUpdateDescriptorSets = mock_update_ds;
    fs_vkCreateCommandPool = mock_create_cp;
    fs_vkDestroyCommandPool = mock_destroy_cp;
    fs_vkAllocateCommandBuffers = mock_alloc_cb;
    fs_vkResetCommandBuffer = mock_reset_cb;
    fs_vkBeginCommandBuffer = mock_begin_cb;
    fs_vkEndCommandBuffer = mock_end_cb;
    fs_vkCreateSemaphore = mock_create_sem;
    fs_vkDestroySemaphore = mock_destroy_sem;
    fs_vkCreateFence = mock_create_fence;
    fs_vkDestroyFence = mock_destroy_fence;
    fs_vkWaitForFences = mock_wait_fences;
    fs_vkResetFences = mock_reset_fences;
    fs_vkCreateAndroidSurfaceKHR = mock_create_surface;
    fs_vkDestroySurfaceKHR = mock_destroy_surface;
    fs_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = mock_get_surface_caps;
    fs_vkGetPhysicalDeviceSurfaceFormatsKHR = mock_get_surface_formats;
    fs_vkCreateSwapchainKHR = mock_create_swapchain;
    fs_vkDestroySwapchainKHR = mock_destroy_swapchain;
    fs_vkGetSwapchainImagesKHR = mock_get_sw_images;
    fs_vkCreateImage = mock_create_image;
    fs_vkDestroyImage = mock_destroy_image;
    fs_vkGetImageMemoryRequirements = mock_get_img_req;
    fs_vkBindImageMemory = mock_bind_img;
    fs_vkCreateImageView = mock_create_iv;
    fs_vkDestroyImageView = mock_destroy_iv;
    fs_vkCreateRenderPass = mock_create_rp;
    fs_vkDestroyRenderPass = mock_destroy_rp;
    fs_vkCreateShaderModule = mock_create_sm;
    fs_vkDestroyShaderModule = mock_destroy_sm;
    fs_vkCreatePipelineLayout = mock_create_pl;
    fs_vkDestroyPipelineLayout = mock_destroy_pl;
    fs_vkCreateGraphicsPipelines = mock_create_gp;
    fs_vkDestroyPipeline = mock_destroy_gp;
    fs_vkCreateFramebuffer = mock_create_fb;
    fs_vkDestroyFramebuffer = mock_destroy_fb;
    fs_vkAcquireNextImageKHR = mock_acquire;
    fs_vkCmdBeginRenderPass = mock_begin_rp;
    fs_vkCmdEndRenderPass = mock_end_rp;
    fs_vkCmdSetViewport = mock_set_vp;
    fs_vkCmdSetScissor = mock_set_sc;
    fs_vkCmdBindPipeline = mock_bind_pipe;
    fs_vkCmdBindDescriptorSets = mock_bind_ds;
    fs_vkCmdBindVertexBuffers = mock_bind_vb;
    fs_vkCmdPushConstants = mock_push_const;
    fs_vkCmdDraw = mock_draw;
    fs_vkCmdPipelineBarrier = mock_barrier;
    fs_vkCmdCopyBufferToImage = mock_copy_b2i;
    fs_vkCmdCopyImageToBuffer = mock_copy_i2b;
    fs_vkQueueSubmit = mock_submit;
    fs_vkQueuePresentKHR = mock_present;
    fs_vkDeviceWaitIdle = mock_dev_idle;
    fs_vkQueueWaitIdle = mock_q_idle;
    return 0;
}

static int approx(float a, float b) { return fabsf(a - b) < 1e-3f; }

/* Simulate yuv.vert on a quad vertex aPos in {-1, +1}^2 -> swapchain NDC (xs, ys),
 * then map to swapchain pixels (px, py) on swapchain_extent,
 * then observe where that physical pixel appears in the user's logical view! */
static void eval_user_view_pixel(const float pc[12], float ax, float ay,
                                 VkExtent2D sw_ext, VkSurfaceTransformFlagBitsKHR pre,
                                 float *out_ux, float *out_uy)
{
    /* yuv.vert */
    float p0 = ax * 0.5f + 0.5f;
    float p1 = ay * 0.5f + 0.5f;
    float x = pc[0] + (pc[2] - pc[0]) * p0;
    float y = pc[1] + (pc[3] - pc[1]) * p1;
    /* mat2(pc.posmat.x, pc.posmat.y, pc.posmat.z, pc.posmat.w) * vec2(x, y) */
    float xs = pc[8] * x + pc[10] * y;
    float ys = pc[9] * x + pc[11] * y;

    /* Swapchain NDC -> physical buffer pixel (0..sw_w, 0..sw_h) */
    float bx = (xs * 0.5f + 0.5f) * (float)sw_ext.width;
    float by = (ys * 0.5f + 0.5f) * (float)sw_ext.height;

    /* Physical portrait panel viewed by user in the orientation corresponding to `pre`:
     *   IDENTITY:   user_x = bx,           user_y = by
     *   ROTATE_90:  phone turned 90° CCW  -> earpiece (by=0) is left, right-edge (bx=W) is top:
     *               user_x = by,           user_y = sw_w - bx
     *   ROTATE_180: phone upside down     -> user_x = sw_w - bx, user_y = sw_h - by
     *   ROTATE_270: phone turned 90° CW   -> charging-port (by=H) is left, left-edge (bx=0) is top:
     *               user_x = sw_h - by,    user_y = bx
     */
    switch (pre) {
    case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
        *out_ux = by;
        *out_uy = (float)sw_ext.width - bx;
        break;
    case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
        *out_ux = (float)sw_ext.width - bx;
        *out_uy = (float)sw_ext.height - by;
        break;
    case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
        *out_ux = (float)sw_ext.height - by;
        *out_uy = bx;
        break;
    default:
        *out_ux = bx;
        *out_uy = by;
        break;
    }
}

static void set_caps(uint32_t logical_w, uint32_t logical_h,
                     VkSurfaceTransformFlagBitsKHR cur, VkSurfaceTransformFlagsKHR supported)
{
    memset(&g_caps, 0, sizeof(g_caps));
    g_caps.minImageCount = 2;
    g_caps.maxImageCount = 4;
    g_caps.currentExtent.width = logical_w;
    g_caps.currentExtent.height = logical_h;
    g_caps.minImageExtent.width = 1;
    g_caps.minImageExtent.height = 1;
    g_caps.maxImageExtent.width = 4096;
    g_caps.maxImageExtent.height = 4096;
    g_caps.currentTransform = cur;
    g_caps.supportedTransforms = supported;
}

static AVFrame *make_dummy_yuv_frame(int w, int h)
{
    AVFrame *f = av_frame_alloc();
    assert(f);
    f->format = AV_PIX_FMT_YUV420P;
    f->width = w;
    f->height = h;
    f->linesize[0] = w;
    f->linesize[1] = (w + 1) / 2;
    f->linesize[2] = (w + 1) / 2;
    f->data[0] = calloc((size_t)f->linesize[0] * h, 1);
    f->data[1] = calloc((size_t)f->linesize[1] * ((h + 1) / 2), 1);
    f->data[2] = calloc((size_t)f->linesize[2] * ((h + 1) / 2), 1);
    assert(f->data[0] && f->data[1] && f->data[2]);
    return f;
}

int main(void)
{
    const VkSurfaceTransformFlagsKHR all_rot =
        VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR |
        VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR |
        VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR |
        VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;

    FSVulkanRenderer *r = fs_vulkan_renderer_create();
    assert(r);
    ANativeWindow win = { .width = 2400, .height = 1080 };

    /* 1. Normal landscape on portrait phone: logical 2400x1080, ROTATE_90 */
    set_caps(2400, 1080, VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, all_rot);
    assert(fs_vulkan_renderer_set_surface(r, &win) == 0);
    assert(g_last_swci.preTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR);
    assert(g_last_swci.imageExtent.width == 1080 && g_last_swci.imageExtent.height == 2400);
    assert(r->logical_extent.width == 2400 && r->logical_extent.height == 1080);
    assert(r->swapchain_extent.width == 1080 && r->swapchain_extent.height == 2400);

    /* Must NOT spuriously rebuild on next frame even when ANativeWindow returns logical 2400x1080 */
    assert(swapchain_needs_rebuild(r) == 0);

    AVFrame *f16x9 = make_dummy_yuv_frame(1920, 1080);

    /* Display 16:9 video in ASPECT_FIT: must land upright at [240..2160] x [0..1080] in user landscape view! */
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    assert(g_last_viewport.width == 1080.0f && g_last_viewport.height == 2400.0f);
    assert(g_draw_count == 1);

    float tlx, tly, trx, try_, brx, bry, blx, bly;
    eval_user_view_pixel(g_draws[0].pc, -1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &tlx, &tly);
    eval_user_view_pixel(g_draws[0].pc,  1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &trx, &try_);
    eval_user_view_pixel(g_draws[0].pc,  1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &brx, &bry);
    eval_user_view_pixel(g_draws[0].pc, -1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &blx, &bly);
    assert(approx(tlx, 240.0f)  && approx(tly, 0.0f));
    assert(approx(trx, 2160.0f) && approx(try_, 0.0f));
    assert(approx(brx, 2160.0f) && approx(bry, 1080.0f));
    assert(approx(blx, 240.0f)  && approx(bly, 1080.0f));
    puts("PASS 1: ROTATE_90 landscape ASPECT_FIT upright & exact 16:9");

    /* 2. ASPECT_FILL in ROTATE_90: 1920x1080 -> [0..2400] x [-135..1215] (exact 16:9) */
    fs_vulkan_renderer_set_scaling_mode(r, FS_SCALING_MODE_ASPECT_FILL);
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    eval_user_view_pixel(g_draws[0].pc, -1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &tlx, &tly);
    eval_user_view_pixel(g_draws[0].pc,  1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &brx, &bry);
    assert(approx(tlx, 0.0f) && approx(tly, -135.0f));
    assert(approx(brx, 2400.0f) && approx(bry, 1215.0f));

    /* FILL in ROTATE_90: [0..2400] x [0..1080] */
    fs_vulkan_renderer_set_scaling_mode(r, FS_SCALING_MODE_FILL);
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    eval_user_view_pixel(g_draws[0].pc, -1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &tlx, &tly);
    eval_user_view_pixel(g_draws[0].pc,  1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &brx, &bry);
    assert(approx(tlx, 0.0f) && approx(tly, 0.0f));
    assert(approx(brx, 2400.0f) && approx(bry, 1080.0f));
    fs_vulkan_renderer_set_scaling_mode(r, FS_SCALING_MODE_ASPECT_FIT);
    puts("PASS 2: ROTATE_90 landscape ASPECT_FILL & FILL exact");

    /* 3. Manual 90 deg CCW user rotation on top of ROTATE_90 landscape:
     * 16:9 video rotated 90° CCW becomes vertical 9:16 of size 607.5 x 1080 centered at x=1200:
     * Top-Left of video moves to user's Bottom-Left (1200 - 303.75 = 896.25, 1080). */
    fs_vulkan_renderer_set_rotate_degrees(r, 0.0f, 0.0f, 90.0f);
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    eval_user_view_pixel(g_draws[0].pc, -1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &tlx, &tly);
    eval_user_view_pixel(g_draws[0].pc,  1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &trx, &try_);
    assert(approx(tlx, 896.25f) && approx(tly, 1080.0f));
    assert(approx(trx, 896.25f) && approx(try_, 0.0f));
    fs_vulkan_renderer_set_rotate_degrees(r, 0.0f, 0.0f, 0.0f);
    puts("PASS 3: Combined user rotation + ROTATE_90 preTransform exact");

    /* 4. Blurred background + Offscreen SCREEN snapshot in ROTATE_90 landscape */
    uint8_t bg_px[4 * 4 * 4];
    memset(bg_px, 0x80, sizeof(bg_px));
    fs_vulkan_renderer_set_background_image(r, bg_px, 4, 4);
    r->snapshot_type = FS_SNAPSHOT_TYPE_SCREEN;
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    /* Snapshot must have logical landscape dimensions 2400x1080, NOT 1080x2400 */
    assert(r->snapshot_ready == 1);
    assert(r->snapshot_w == 2400 && r->snapshot_h == 1080);
    /* Find main-pass bg draw (has ROTATE_90 posmat) and snapshot bg/video draws (identity posmat) */
    int main_bg_ok = 0, snap_bg_ok = 0, snap_vid_ok = 0;
    for (int i = 0; i < g_draw_count; i++) {
        if (g_draws[i].pipeline == r->bg_draw_pipeline) {
            if (approx(g_draws[i].pc[8], 0.0f) && approx(g_draws[i].pc[9], 1.0f) &&
                approx(g_draws[i].pc[10], -1.0f) && approx(g_draws[i].pc[11], 0.0f)) {
                main_bg_ok = 1;
            } else if (approx(g_draws[i].pc[8], 1.0f) && approx(g_draws[i].pc[9], 0.0f) &&
                       approx(g_draws[i].pc[10], 0.0f) && approx(g_draws[i].pc[11], 1.0f)) {
                snap_bg_ok = 1;
            }
        } else if (g_draws[i].pipeline == r->pipeline) {
            if (approx(g_draws[i].pc[8], 1.0f) && approx(g_draws[i].pc[9], 0.0f) &&
                approx(g_draws[i].pc[10], 0.0f) && approx(g_draws[i].pc[11], 1.0f)) {
                snap_vid_ok = 1;
            }
        }
    }
    assert(main_bg_ok && snap_bg_ok && snap_vid_ok);
    free(r->snapshot_pixels);
    r->snapshot_pixels = NULL;
    fs_vulkan_renderer_set_background_image(r, NULL, 0, 0);
    puts("PASS 4: Blurred background pre-rotated on screen; SCREEN snapshot stays logical 2400x1080 upright");

    /* 5. Flip sensorLandscape from ROTATE_90 -> ROTATE_270 (same 2400x1080 logical extent!) */
    int prev_creates = g_swapchain_create_count;
    set_caps(2400, 1080, VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR, all_rot);
    assert(swapchain_needs_rebuild(r) == 1);
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    assert(g_swapchain_create_count == prev_creates + 1);
    assert(g_last_swci.preTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR);
    assert(g_last_swci.imageExtent.width == 1080 && g_last_swci.imageExtent.height == 2400);
    assert(swapchain_needs_rebuild(r) == 0);

    eval_user_view_pixel(g_draws[0].pc, -1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &tlx, &tly);
    eval_user_view_pixel(g_draws[0].pc,  1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &trx, &try_);
    eval_user_view_pixel(g_draws[0].pc,  1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &brx, &bry);
    eval_user_view_pixel(g_draws[0].pc, -1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &blx, &bly);
    assert(approx(tlx, 240.0f)  && approx(tly, 0.0f));
    assert(approx(trx, 2160.0f) && approx(try_, 0.0f));
    assert(approx(brx, 2160.0f) && approx(bry, 1080.0f));
    assert(approx(blx, 240.0f)  && approx(bly, 1080.0f));
    puts("PASS 5: ROTATE_90 -> ROTATE_270 detected, rebuilt, upright & exact 16:9");

    /* 6. Upside-down portrait: logical 1080x2400, ROTATE_180 (extents NOT swapped) */
    set_caps(1080, 2400, VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR, all_rot);
    assert(swapchain_needs_rebuild(r) == 1);
    g_draw_count = 0;
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    assert(g_last_swci.preTransform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR);
    assert(g_last_swci.imageExtent.width == 1080 && g_last_swci.imageExtent.height == 2400);
    eval_user_view_pixel(g_draws[0].pc, -1.0f, -1.0f, r->swapchain_extent, r->pre_transform, &tlx, &tly);
    eval_user_view_pixel(g_draws[0].pc,  1.0f,  1.0f, r->swapchain_extent, r->pre_transform, &brx, &bry);
    /* 16:9 in 1080x2400 portrait: width=1080, height=607.5 -> y in [896.25, 1503.75] */
    assert(approx(tlx, 0.0f) && approx(tly, 896.25f));
    assert(approx(brx, 1080.0f) && approx(bry, 1503.75f));
    puts("PASS 6: ROTATE_180 upside-down portrait upright & exact 16:9");

    /* 7. Unsupported exotic transform falls back to IDENTITY without swapping extent */
    set_caps(2400, 1080, VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR,
             VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR | VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR);
    assert(swapchain_needs_rebuild(r) == 1);
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    assert(g_last_swci.preTransform == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
    assert(g_last_swci.imageExtent.width == 2400 && g_last_swci.imageExtent.height == 1080);
    assert(swapchain_needs_rebuild(r) == 0);
    puts("PASS 7: Unsupported mirror transform falls back safely to IDENTITY");

    /* 8. UINT32_MAX currentExtent falls back to ANativeWindow size and still pre-rotates */
    win.width = 2400;
    win.height = 1080;
    set_caps(UINT32_MAX, UINT32_MAX, VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, all_rot);
    assert(swapchain_needs_rebuild(r) == 1);
    assert(fs_vulkan_renderer_display(r, f16x9, 1920, 1080, 0, 1, 1) == 0);
    assert(g_last_swci.preTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR);
    assert(g_last_swci.imageExtent.width == 1080 && g_last_swci.imageExtent.height == 2400);
    assert(r->logical_extent.width == 2400 && r->logical_extent.height == 1080);
    puts("PASS 8: UINT32_MAX currentExtent uses ANativeWindow size with pre-rotation");

    av_frame_free(&f16x9);
    fs_vulkan_renderer_destroy(r);
    free(g_dummy_mem);
    puts("ALL VULKAN PRETRANSFORM TESTS PASSED");
    return 0;
}
'''


def main():
    ndk = Path(os.environ.get("ANDROID_NDK_HOME", str(Path.home() / "Library/Android/sdk/ndk/27.3.13750724")))
    ndk_inc = ndk / "toolchains/llvm/prebuilt/darwin-x86_64/sysroot/usr/include"
    if not (ndk_inc / "vulkan/vulkan.h").exists():
        raise SystemExit(f"Android NDK Vulkan headers not found under {ndk_inc}")

    with tempfile.TemporaryDirectory(prefix="fs-vk-pretransform-") as tmp:
        tmp_path = Path(tmp)
        inc = tmp_path / "include"
        inc.mkdir()
        shutil.copytree(ndk_inc / "vulkan", inc / "vulkan")
        shutil.copytree(ndk_inc / "vk_video", inc / "vk_video")
        shutil.copy(ndk_inc / "jni.h", inc / "jni.h")

        (inc / "android").mkdir()
        (inc / "android/native_window.h").write_text(
            "#pragma once\n"
            "#include <stdint.h>\n"
            "typedef struct ANativeWindow ANativeWindow;\n"
            "int32_t ANativeWindow_getWidth(ANativeWindow *w);\n"
            "int32_t ANativeWindow_getHeight(ANativeWindow *w);\n"
        )
        (inc / "android/hardware_buffer.h").write_text(
            "#pragma once\n"
            "typedef struct AHardwareBuffer AHardwareBuffer;\n"
        )
        (inc / "android/log.h").write_text(
            "#pragma once\n"
            "#define ANDROID_LOG_VERBOSE 2\n"
            "#define ANDROID_LOG_DEBUG 3\n"
            "#define ANDROID_LOG_INFO 4\n"
            "#define ANDROID_LOG_WARN 5\n"
            "#define ANDROID_LOG_ERROR 6\n"
            "static inline int __android_log_print(int p, const char *t, const char *f, ...) "
            "{ (void)p; (void)t; (void)f; return 0; }\n"
        )
        (inc / "libavutil").mkdir()
        (inc / "libavutil/intreadwrite.h").write_text(
            "#pragma once\n"
            "#define AV_RL16(p) ((p)[0] | ((p)[1] << 8))\n"
            "#define AV_WL16(p, v) do { unsigned value = (v); (p)[0] = (uint8_t)value; "
            "(p)[1] = (uint8_t)(value >> 8); } while (0)\n"
        )
        (inc / "libavutil/pixfmt.h").write_text(
            "#pragma once\n"
            "enum AVPixelFormat {\n"
            "    AV_PIX_FMT_YUV420P = 0,\n"
            "    AV_PIX_FMT_YUVJ420P = 12,\n"
            "    AV_PIX_FMT_YUV420P10LE = 64,\n"
            "    AV_PIX_FMT_MEDIACODEC = 165,\n"
            "};\n"
            "enum AVColorSpace { AVCOL_SPC_BT709 = 1, AVCOL_SPC_BT470BG = 5, "
            "AVCOL_SPC_SMPTE170M = 6, AVCOL_SPC_BT2020_NCL = 9, "
            "AVCOL_SPC_BT2020_CL = 10 };\n"
            "enum AVColorRange { AVCOL_RANGE_UNSPECIFIED = 0, AVCOL_RANGE_MPEG = 1, AVCOL_RANGE_JPEG = 2 };\n"
            "enum AVColorTransferCharacteristic { AVCOL_TRC_SMPTE2084 = 16, AVCOL_TRC_ARIB_STD_B67 = 18 };\n"
        )
        (inc / "libavutil/frame.h").write_text(
            "#pragma once\n"
            "#include <stddef.h>\n"
            "#include <stdint.h>\n"
            "#include \"libavutil/pixfmt.h\"\n"
            "typedef struct AVFrame {\n"
            "    uint8_t *data[4];\n"
            "    int linesize[4];\n"
            "    int width, height, format;\n"
            "    enum AVColorSpace colorspace;\n"
            "    enum AVColorRange color_range;\n"
            "    enum AVColorTransferCharacteristic color_trc;\n"
            "} AVFrame;\n"
            "AVFrame *av_frame_alloc(void);\n"
            "void av_frame_free(AVFrame **frame);\n"
            "void *av_malloc(size_t size);\n"
            "void av_free(void *ptr);\n"
        )
        (inc / "libavutil/pixdesc.h").write_text(
            "#pragma once\n"
            "#include \"libavutil/pixfmt.h\"\n"
            "typedef struct AVComponentDescriptor { int depth; } AVComponentDescriptor;\n"
            "typedef struct AVPixFmtDescriptor { AVComponentDescriptor comp[4]; } AVPixFmtDescriptor;\n"
            "const AVPixFmtDescriptor *av_pix_fmt_desc_get(enum AVPixelFormat pix_fmt);\n"
        )
        (inc / "libavutil/imgutils.h").write_text(
            "#pragma once\n"
            "#include <stdint.h>\n"
            "#include \"libavutil/pixfmt.h\"\n"
            "void av_image_copy_plane(uint8_t *dst, int dst_linesize, const uint8_t *src, int src_linesize, int bytewidth, int height);\n"
            "int av_image_get_buffer_size(enum AVPixelFormat pix_fmt, int width, int height, int align);\n"
            "int av_image_fill_arrays(uint8_t *dst_data[4], int dst_linesize[4], const uint8_t *src, enum AVPixelFormat pix_fmt, int width, int height, int align);\n"
        )
        (inc / "libswscale").mkdir()
        (inc / "libswscale/swscale.h").write_text(
            "#pragma once\n"
            "#include <stdint.h>\n"
            "#include \"libavutil/pixfmt.h\"\n"
            "#define SWS_BILINEAR 2\n"
            "struct SwsContext;\n"
            "struct SwsContext *sws_getCachedContext(struct SwsContext *ctx, int sw, int sh, enum AVPixelFormat sf, int dw, int dh, enum AVPixelFormat df, int flags, void *a, void *b, const double *c);\n"
            "int sws_scale(struct SwsContext *c, const uint8_t *const s[], const int ss[], int sy, int sh, uint8_t *const d[], const int ds[]);\n"
            "void sws_freeContext(struct SwsContext *c);\n"
        )
        (inc / "libavcodec").mkdir()
        (inc / "libavcodec/mediacodec.h").write_text(
            "#pragma once\n"
            "typedef struct AVMediaCodecBuffer AVMediaCodecBuffer;\n"
            "int av_mediacodec_release_buffer(AVMediaCodecBuffer *buffer, int render);\n"
        )

        test_c = tmp_path / "test_vulkan_pretransform.c"
        test_c.write_text(HARNESS)
        exe = tmp_path / "test_vulkan_pretransform"

        cmd = [
            "clang",
            "-std=gnu11",
            "-g",
            "-O1",
            "-Wall",
            "-Wextra",
            "-Wno-missing-field-initializers",
            "-Wno-unused-function",
            "-fsanitize=address,undefined",
            "-D__ANDROID__=1",
            "-I", str(inc),
            "-I", str(MEDIA),
            "-I", str(MEDIA / "ijksdl/android/vulkan"),
            str(test_c),
            "-lm",
            "-o", str(exe),
        ]
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
