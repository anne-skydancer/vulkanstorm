// SPDX-License-Identifier: GPL-3.0-or-later
// A system-avatar influence is a row number plus its blend with the next
// row. The viewer packs the three axes in consecutive groups of fifteen.
struct AvatarPose
{
    float4 axes[45];
};
[[vk::binding(5, 0)]] ConstantBuffer<AvatarPose> avatar;

float4x4 systemSkin(float4 influence)
{
    int a = min(int(floor(influence.x)), 14);
    int b = min(a + 1, 14);
    float t = frac(influence.x);
    return float4x4(lerp(avatar.axes[a], avatar.axes[b], t),
                    lerp(avatar.axes[15 + a], avatar.axes[15 + b], t),
                    lerp(avatar.axes[30 + a], avatar.axes[30 + b], t),
                    float4(0, 0, 0, 1));
}

[shader("vertex")]
float4 checkAvatar(float4 influence : BLENDWEIGHT, float4 point : POSITION) : SV_Position
{
    return mul(systemSkin(influence), point);
}

// Both variants export passTextureIndex. A nonindexed material consumes
// neither an attribute nor a varying, even on a rigged draw.
[shader("vertex")]
void indexedTexture(int texture_index : TEXCOORD0, out nointerpolation int vary_texture_index : TEXCOORD0)
{
    vary_texture_index = texture_index;
}

[shader("vertex")]
void nonindexedTexture()
{
}
