// Shadow map depth pass: vertex shader only, no descriptor sets.
// Root constants (space0, b0): model matrix and the light's view-projection (128 bytes).
// Vertex inputs must match NRIVertex (locations 0/1/2), even if only the position is used.

struct ShadowConstants
{
    float4x4 Model;
    float4x4 LightViewProj;
};

[[vk::push_constant]] ConstantBuffer<ShadowConstants> shadow : register(b0, space0);

struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float2 TexCoord : TEXCOORD0;
    [[vk::location(2)]] float3 Normal : NORMAL;
};

float4 vs_main(VertexInput input) : SV_Position
{
    float4 world = mul(float4(input.Position, 1.0), shadow.Model);
    return mul(world, shadow.LightViewProj);
}
