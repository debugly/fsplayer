/*****************************************************************************
 * ijksdl_vout_android_vulkan.h
 *****************************************************************************
 *
 * Copyright (c) 2019 debugly <qianlongxu@gmail.com>
 *
 * This file is part of FSPlayer.
 *
 * FSPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FSPlayer is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FSPlayer; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#ifndef IJKSDL_ANDROID__IJKSDL_VOUT_ANDROID_VULKAN_H
#define IJKSDL_ANDROID__IJKSDL_VOUT_ANDROID_VULKAN_H

#include <jni.h>
#include "../ijksdl_stdinc.h"
#include "../ijksdl_vout.h"
#include "../ijksdl_gpu.h"

/*
 * 安卓 Vulkan 视频渲染器（全新实现，替代 OpenGL ES / ANativeWindow 方案）。
 *
 * 软解路径：FFmpeg 软解出的 YUV AVFrame -> 上传到 Vulkan 纹理 ->
 * YUV->RGB 转换管线 -> swapchain 呈现到 Android Surface。
 *
 * 硬解零拷贝路径：MediaCodec -> AImageReader(gralloc) -> VkImage 外部显存 ->
 * 采样器上的 YCbCr 转换 -> swapchain 呈现。
 */

/* Auto: Vulkan on API 24+, ES3 on API 23 / unavailable Vulkan loader.
 * debug.fsplayer.renderer=gles3|vulkan overrides selection for diagnostics. */
enum {
    SDL_ANDROID_RENDERER_AUTO = 0,
    SDL_ANDROID_RENDERER_OPENGL = 1,
    SDL_ANDROID_RENDERER_VULKAN = 2,
};
/* Create an inert per-player wrapper; prepare after applying video-renderer. */
SDL_Vout *SDL_VoutAndroid_CreateForAndroid(void);
int SDL_VoutAndroid_PrepareRenderer(SDL_Vout *vout, int backend);
/* Actual initialized backend, or zero before successful initialization. */
int SDL_VoutAndroid_GetRendererType(SDL_Vout *vout);
SDL_Vout *SDL_VoutAndroid_CreateForOpenGLES3(void);
SDL_Vout *SDL_VoutAndroid_CreateForVulkan(void);

/* 由上层 (ijkmp_android_set_surface) 调用，把 Java Surface 传给渲染器。 */
void SDL_VoutAndroid_SetAndroidSurface(JNIEnv *env, SDL_Vout *vout, jobject android_surface);
int  SDL_VoutAndroid_HasAndroidSurface(SDL_Vout *vout);
jobject SDL_VoutAndroid_GetAndroidSurface(JNIEnv *env, SDL_Vout *vout);
int  SDL_VoutAndroid_SetDirectMediaCodec(SDL_Vout *vout, int enabled);
void SDL_VoutAndroid_ClearDirectMediaCodecFrame(SDL_Vout *vout);
int  SDL_VoutAndroid_IsDirectMediaCodec(SDL_Vout *vout);

/*
 * 硬解零拷贝通路是否可用（Vulkan 1.1 + AImageReader + 外部显存扩展）。
 * 不可用时上层应保持软解。
 */
int SDL_VoutAndroid_IsMediaCodecSupported(SDL_Vout *vout);
/* Internal backend query for stream-specific decode capability checks. */
int SDL_VoutAndroid_IsOpenGLES3(SDL_Vout *vout);

/*
 * 返回 AImageReader 的输出 Surface，供 MediaCodec 作为解码输出目标。
 * 返回 NewLocalRef，调用方负责 DeleteLocalRef；不支持时返回 NULL。
 */
jobject SDL_VoutAndroid_GetMediaCodecSurface(JNIEnv *env, SDL_Vout *vout);

/*
 * 返回字幕用的 SDL_GPU（和渲染器共用 Vulkan device）。
 *
 * 所有权归 ffplayer（ffp_destroy 里 SDL_GPUFreeP 释放），vout 只是在销毁前
 * 调 SDL_VulkanGPU_DetachDevice 释放它的 Vulkan 资源；vout 自身不释放它。
 * 不可用时返回 NULL（字幕功能应关闭）。
 */
SDL_GPU *SDL_VoutAndroid_GetGPU(SDL_Vout *vout);

/*
 * 设置画面缩放模式：0 等比完整显示（默认）1 等比铺满 2 非等比拉伸，
 * 取值见 vulkan/fs_vulkan_renderer.h 的 FSScalingMode（对齐 iOS 的 FSScalingMode）。
 * 播放中随时可调用，下一帧生效。
 */
void SDL_VoutAndroid_SetScalingMode(SDL_Vout *vout, int mode);

/*
 * 设置画面手动三轴旋转（度），语义对齐 iOS 的 xRotateDegrees/yRotateDegrees/
 * zRotateDegrees（FSVideoRenderingProtocol.h）：三轴都是 0 时与原行为完全一致。
 * 播放中随时可调用，下一帧生效。
 */
void SDL_VoutAndroid_SetRotateDegrees(SDL_Vout *vout, float x, float y, float z);

/*
 * 设置高斯模糊背景（语义对齐 iOS 的 backgroundImage/backgroundBlurIterations/
 * backgroundBlurSigma）。pixels 是 RGBA8888，需已降采样到最长边 400；传 NULL 清除。
 * 播放中随时可调用，下一帧生效。
 */
void SDL_VoutAndroid_SetBackgroundImage(SDL_Vout *vout, const void *pixels, int width, int height);
void SDL_VoutAndroid_SetBackgroundBlur(SDL_Vout *vout, int iterations, float sigma);

/*
 * 色彩调整（亮度/饱和度/对比度），对齐 iOS 的 colorPreference，默认都是 1.0；
 * 只作用于视频画面，不影响字幕。
 */
void SDL_VoutAndroid_SetColorAdjust(SDL_Vout *vout, float brightness, float saturation, float contrast);
/* 无视频区域（黑边）的背景色，0~255，默认黑。对齐 iOS 的 -setBackgroundColor:g:b:。 */
void SDL_VoutAndroid_SetBackgroundColor(SDL_Vout *vout, int red, int green, int blue);

/*
 * HDR：allow 对应 iOS 的 allowHDRDirectDisplay（默认允许）；
 * 屏不支持直出（当前 8bit UNORM 交换链）时一律按 iOS 的 hdr2sdr 做色调映射。
 */
void SDL_VoutAndroid_SetAllowHDRDirectDisplay(SDL_Vout *vout, int allow);
/* 是否正在直显 HDR（iOS 的 directDisplayHDRSupportted） */
int  SDL_VoutAndroid_IsDirectDisplayHDRSupported(SDL_Vout *vout);
/* 当前帧是不是 HDR 内容（BT.2020，和 iOS 的 isHDRContent 同规则） */
int  SDL_VoutAndroid_IsHDRContent(SDL_Vout *vout);

/*
 * 取一张快照：在渲染线程上把当前帧重画到离屏图像再回读。
 * type 见 vulkan/fs_vulkan_renderer.h 的 FSSnapshotType（对齐 iOS 的 FSSnapshotType）。
 * 成功返回 0，*out_pixels 是 malloc 出来的 RGBA8888（宽*高*4，行紧凑），调用方 free。
 * 会阻塞等待渲染线程，最长约 5 秒。
 */
int SDL_VoutAndroid_TakeSnapshot(SDL_Vout *vout, int type,
                                 int *out_w, int *out_h, void **out_pixels);

#endif
