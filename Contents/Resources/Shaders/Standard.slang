// Standard material: glTF 2.0 metallic-roughness PBR.
//
// Binding layout (shared by every material shader; NRIStandardMaterial builds the matching pipeline layout).
// Vulkan bindings equal register indices, so indices are unique per space across b/t/s:
//   space0 (material)  b0 MaterialParams
//                      t1 base color, t2 metallic-roughness, t3 normal, t4 occlusion, t5 emissive
//                      s6..s10 one sampler per texture, same order
//   space1 (camera)    b0 CameraData
//   root constants     ObjectData (model + normal matrix), register space 2
//
// Matrices are uploaded from glm (column-major) and used as mul(vector, matrix).
// Textures are RGBA8_UNORM: base color and emissive are decoded from sRGB here, and the
// result is encoded back to sRGB because the swap chain is UNORM.

struct CameraData
{
    float4x4 ViewProj;
    float4 Position;
};

struct MaterialParams
{
    float4 BaseColorFactor;
    float4 EmissiveFactorAlphaCutoff; // xyz emissive, w alpha cutoff
    float MetallicFactor;
    float RoughnessFactor;
    float NormalScale;
    float OcclusionStrength;
    uint Flags;
    uint Pad0;
    uint Pad1;
    uint Pad2;
};

struct ObjectData
{
    float4x4 Model;
    float4x4 NormalMatrix;
};

static const uint MATERIAL_FLAG_ALPHA_MASK = 1u << 0;
static const uint MATERIAL_FLAG_NORMAL_MAP = 1u << 1;
static const uint MATERIAL_FLAG_DOUBLE_SIDED = 1u << 2;

[[vk::binding(0, 0)]] ConstantBuffer<MaterialParams> material : register(b0, space0);
[[vk::binding(1, 0)]] Texture2D BaseColorTexture : register(t1, space0);
[[vk::binding(2, 0)]] Texture2D MetallicRoughnessTexture : register(t2, space0);
[[vk::binding(3, 0)]] Texture2D NormalTexture : register(t3, space0);
[[vk::binding(4, 0)]] Texture2D OcclusionTexture : register(t4, space0);
[[vk::binding(5, 0)]] Texture2D EmissiveTexture : register(t5, space0);
[[vk::binding(6, 0)]] SamplerState BaseColorSampler : register(s6, space0);
[[vk::binding(7, 0)]] SamplerState MetallicRoughnessSampler : register(s7, space0);
[[vk::binding(8, 0)]] SamplerState NormalSampler : register(s8, space0);
[[vk::binding(9, 0)]] SamplerState OcclusionSampler : register(s9, space0);
[[vk::binding(10, 0)]] SamplerState EmissiveSampler : register(s10, space0);

[[vk::binding(0, 1)]] ConstantBuffer<CameraData> camera : register(b0, space1);

[[vk::push_constant]] ConstantBuffer<ObjectData> object : register(b0, space2);

// Fixed scene lighting until the engine has light components.
static const float3 LIGHT_DIRECTION = float3(-0.4, -1.0, -0.3); // direction the light travels
static const float3 LIGHT_COLOR = float3(3.0, 2.9, 2.7);
static const float3 AMBIENT_COLOR = float3(0.30, 0.32, 0.36);
static const float PI = 3.14159265;

struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float2 TexCoord : TEXCOORD0;
    [[vk::location(2)]] float3 Normal : NORMAL;
};

struct VertexOutput
{
    float4 ClipPosition : SV_Position;
    float3 WorldPosition : POSITION1;
    float3 WorldNormal : NORMAL;
    float2 TexCoord : TEXCOORD0;
};

VertexOutput vs_main(VertexInput input)
{
    VertexOutput output;
    float4 world = mul(float4(input.Position, 1.0), object.Model);
    output.WorldPosition = world.xyz;
    output.WorldNormal = mul(float4(input.Normal, 0.0), object.NormalMatrix).xyz;
    output.TexCoord = input.TexCoord;
    output.ClipPosition = mul(world, camera.ViewProj);
    return output;
}

float3 SrgbToLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

// Normal mapping without vertex tangents: builds the tangent frame from screen-space derivatives.
float3 PerturbNormal(float3 normal, float3 position, float2 uv, float3 tangentNormal)
{
    float3 dp1 = ddx(position);
    float3 dp2 = ddy(position);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);

    float3 dp2perp = cross(dp2, normal);
    float3 dp1perp = cross(normal, dp1);
    float3 tangent = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 bitangent = dp2perp * duv1.y + dp1perp * duv2.y;

    float invMax = rsqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1e-12));
    float3x3 tbn = float3x3(tangent * invMax, bitangent * invMax, normal);
    return normalize(mul(tangentNormal, tbn));
}

float DistributionGGX(float nDotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

float GeometrySmith(float nDotV, float nDotL, float roughness)
{
    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    float gv = nDotV / (nDotV * (1.0 - k) + k);
    float gl = nDotL / (nDotL * (1.0 - k) + k);
    return gv * gl;
}

float3 FresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

float4 fs_main(VertexOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    float4 baseColorSample = BaseColorTexture.Sample(BaseColorSampler, input.TexCoord);
    float4 baseColor = float4(SrgbToLinear(baseColorSample.rgb), baseColorSample.a) * material.BaseColorFactor;

    if ((material.Flags & MATERIAL_FLAG_ALPHA_MASK) != 0 && baseColor.a < material.EmissiveFactorAlphaCutoff.w)
        discard;

    // glTF: roughness in G, metallic in B
    float4 mr = MetallicRoughnessTexture.Sample(MetallicRoughnessSampler, input.TexCoord);
    float metallic = saturate(material.MetallicFactor * mr.b);
    float roughness = clamp(material.RoughnessFactor * mr.g, 0.04, 1.0);

    float3 normal = normalize(input.WorldNormal);
    if ((material.Flags & MATERIAL_FLAG_DOUBLE_SIDED) != 0 && !isFrontFace)
        normal = -normal;
    if ((material.Flags & MATERIAL_FLAG_NORMAL_MAP) != 0)
    {
        float3 tangentNormal = NormalTexture.Sample(NormalSampler, input.TexCoord).xyz * 2.0 - 1.0;
        tangentNormal.xy *= material.NormalScale;
        normal = PerturbNormal(normal, input.WorldPosition, input.TexCoord, normalize(tangentNormal));
    }

    float3 viewDir = normalize(camera.Position.xyz - input.WorldPosition);
    float3 lightDir = normalize(-LIGHT_DIRECTION);
    float3 halfDir = normalize(viewDir + lightDir);

    float nDotL = saturate(dot(normal, lightDir));
    float nDotV = max(dot(normal, viewDir), 1e-4);
    float nDotH = saturate(dot(normal, halfDir));
    float vDotH = saturate(dot(viewDir, halfDir));

    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float3 fresnel = FresnelSchlick(vDotH, f0);
    float3 specular = DistributionGGX(nDotH, roughness) * GeometrySmith(nDotV, nDotL, roughness) * fresnel / max(4.0 * nDotV * nDotL, 1e-4);
    float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * baseColor.rgb / PI;

    float occlusion = lerp(1.0, OcclusionTexture.Sample(OcclusionSampler, input.TexCoord).r, material.OcclusionStrength);
    float3 ambient = AMBIENT_COLOR * baseColor.rgb * lerp(1.0, 0.5, metallic) * occlusion;
    float3 emissive = SrgbToLinear(EmissiveTexture.Sample(EmissiveSampler, input.TexCoord).rgb) * material.EmissiveFactorAlphaCutoff.xyz;

    float3 color = (diffuse + specular) * LIGHT_COLOR * nDotL + ambient + emissive;

    // Simple exposure-preserving tone map before display encoding.
    color = color / (1.0 + color);
    return float4(LinearToSrgb(color), baseColor.a);
}
