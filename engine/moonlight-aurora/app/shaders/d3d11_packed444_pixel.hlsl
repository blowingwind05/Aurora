// SPDX-License-Identifier: GPL-3.0-only
Texture2D<float4> video : register(t0);
SamplerState videoSampler : register(s0);

cbuffer CSC_CONST_BUF : register(b0)
{
    float3x3 cscMatrix;
    float3 offsets;
};

float4 main(float4 position : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET
{
    float4 packed = video.Sample(videoSampler, uv);
#ifdef Y410
    float3 yuv = packed.grb; // U10 Y10 V10 A2
#else
    float3 yuv = packed.bgr; // V8 U8 Y8 A8
#endif
    return float4(mul(yuv - offsets, cscMatrix), 1.0f);
}
