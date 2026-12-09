#version 310 es

// YUV420P（3 平面纹理，8bit 用 R8_UNORM / 10bit 用 R16_UNORM）-> RGB
// 矩阵和采样范围由当前帧决定，HDR 再进行色调映射或直显。

precision highp float;

layout(binding = 1) uniform highp sampler2D yTex;
layout(binding = 2) uniform highp sampler2D uTex;
layout(binding = 3) uniform highp sampler2D vTex;

#include "hdr_common.glsl"

// 片元侧 push constant，块内偏移必须显式写成绝对偏移：
// VkPushConstantRange 的 offset 只声明这一段归哪个 stage 用，不写就会从 0 读（读到顶点段的 rect）。
layout(push_constant) uniform PicturePush {
    layout(offset = 48) vec4 adjust;   // (brightness, saturation, contrast, on)
    layout(offset = 64) vec4 hdr;      // (hdrContent, hdrDisplay, transferFunc, bits)
                                       // bits: 1 = 10bit 输入，2 = full range
    layout(offset = 80) vec4 chroma;   // (R*Cr, G*Cb, G*Cr, B*Cb) 系数
} cp;

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

// 和 iOS 逐字对应的调整：先对比度（绕 0.5），再亮度偏移，最后按 luma 拉饱和度
vec3 rgb_adjust(vec3 rgb, vec4 a)
{
    float B = a.x;
    float S = a.y;
    float C = a.z;
    if (a.w > 0.99) {
        rgb = (rgb - 0.5) * C + 0.5;
        rgb = rgb + (0.75 * B - 0.5) / 2.5 - 0.1;
        vec3 intensity = rgb * vec3(0.299, 0.587, 0.114);
        return intensity + S * (rgb - intensity);
    }
    return rgb;
}

void main()
{
    vec3 yuv = vec3(texture(yTex, vUV).r, texture(uTex, vUV).r, texture(vTex, vUV).r);

    int bits = int(cp.hdr.w + 0.5);      // bit0 = 10bit 输入，bit1 = full range
    bool is10bit   = (bits & 1) != 0;
    bool fullRange = (bits & 2) != 0;

    // R16_UNORM 的 10 位码值左对齐，采样后恢复原始码值。
    float maxCode = is10bit ? 1023.0 : 255.0;
    float factor = is10bit ? 4.0 : 1.0;
    yuv = yuv * (is10bit ? 65535.0 / 64.0 : 255.0) -
          vec3(fullRange ? 0.0 : 16.0, 128.0, 128.0) * factor;
    yuv /= fullRange ? vec3(maxCode) : vec3(219.0, 224.0, 224.0) * factor;

    vec3 rgb = yuv.xxx + vec3(cp.chroma.x * yuv.z,
                             cp.chroma.y * yuv.y + cp.chroma.z * yuv.z,
                             cp.chroma.w * yuv.y);
    if (cp.hdr.x > 0.5) {
        int tf = int(cp.hdr.z + 0.5);
        rgb = max(rgb, vec3(0.0));
        rgb = (cp.hdr.y > 0.5) ? hdr_direct(rgb, tf) : hdr2sdr(rgb, tf);
    }

    outColor = vec4(rgb_adjust(rgb, cp.adjust), 1.0);
}
