// Standard material: glTF 2.0 metallic-roughness PBR.
//
// Binding layout (shared by every material shader; NRIStandardMaterial builds the matching pipeline layout).
// Vulkan bindings equal register indices, so indices are unique per space across b/t/s:
//   space0 (material)  b0 MaterialParams
//                      t1 base color, t2 metallic-roughness, t3 normal, t4 occlusion, t5 emissive
//                      s6..s10 one sampler per texture, same order
//   space1 (frame)     b0 CameraData, b1 LightData, t2 shadow map, s3 shadow comparison sampler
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

// Must match NRILight / NRILightBufferData (NRIFrameResources.hpp).
static const uint MAX_LIGHTS = 16;
static const float LIGHT_DIRECTIONAL = 0.0;
static const float LIGHT_POINT = 1.0;
static const float LIGHT_SPOT = 2.0;

struct Light
{
    float4 PositionRange;       // xyz world position, w range (0 = infinite)
    float4 DirectionType;       // xyz direction the light travels, w type
    float4 ColorIntensity;      // rgb color, a intensity
    float4 SpotShadow;          // x cos(inner cone), y cos(outer cone), z casts the shadow map (1/0)
};

struct LightData
{
    float4 AmbientColor;        // rgb ambient radiance
    uint4 Info;                 // x light count, y shadows enabled
    float4x4 ShadowViewProj;
    float4 ShadowParams;        // x 1 / map size, y depth bias, z normal offset (world units), w unused
    Light Lights[MAX_LIGHTS];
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
[[vk::binding(1, 1)]] ConstantBuffer<LightData> lighting : register(b1, space1);
[[vk::binding(2, 1)]] Texture2D ShadowMap : register(t2, space1);
[[vk::binding(3, 1)]] SamplerComparisonState ShadowSampler : register(s3, space1);

[[vk::push_constant]] ConstantBuffer<ObjectData> object : register(b0, space2);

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

// 1 = lit, 0 = in shadow. The position is pushed along the normal (scaled by how grazing the light is)
// to avoid self-shadowing acne, then compared with a 3x3 PCF kernel.
float SampleShadow(float3 worldPosition, float3 worldNormal, float3 lightDir)
{
    float grazing = 1.0 - saturate(dot(worldNormal, lightDir));
    float3 offsetPosition = worldPosition + worldNormal * lighting.ShadowParams.z * (0.5 + grazing);
    float4 lightClip = mul(float4(offsetPosition, 1.0), lighting.ShadowViewProj);
    float3 ndc = lightClip.xyz / lightClip.w;
    // Clip space follows the D3D convention on every API (NRI flips the Vulkan viewport): +Y is the top row.
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0) || ndc.z > 1.0)
        return 1.0;

    float reference = ndc.z - lighting.ShadowParams.y;
    float texel = lighting.ShadowParams.x;
    float lit = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
            lit += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(x, y) * texel, reference);
    }
    return lit / 9.0;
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
    float nDotV = max(dot(normal, viewDir), 1e-4);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);

    float3 direct = float3(0.0, 0.0, 0.0);
    uint lightCount = min(lighting.Info.x, MAX_LIGHTS);
    for (uint i = 0; i < lightCount; ++i)
    {
        Light light = lighting.Lights[i];
        float3 lightDir;
        float attenuation = 1.0;

        if (light.DirectionType.w == LIGHT_DIRECTIONAL)
        {
            lightDir = -light.DirectionType.xyz;
        }
        else
        {
            float3 toLight = light.PositionRange.xyz - input.WorldPosition;
            float distanceSq = max(dot(toLight, toLight), 1e-4);
            lightDir = toLight * rsqrt(distanceSq);
            attenuation = 1.0 / distanceSq;
            // KHR_lights_punctual recommended range falloff
            if (light.PositionRange.w > 0.0)
            {
                float ratio = distanceSq / (light.PositionRange.w * light.PositionRange.w);
                attenuation *= saturate(1.0 - ratio * ratio) * saturate(1.0 - ratio * ratio);
            }
            if (light.DirectionType.w == LIGHT_SPOT)
            {
                float cd = dot(light.DirectionType.xyz, -lightDir);
                float t = saturate((cd - light.SpotShadow.y) / max(light.SpotShadow.x - light.SpotShadow.y, 1e-4));
                attenuation *= t * t;
            }
        }

        float nDotL = saturate(dot(normal, lightDir));
        if (nDotL <= 0.0 || attenuation <= 0.0) continue;

        if (light.SpotShadow.z > 0.5 && lighting.Info.y != 0)
            attenuation *= SampleShadow(input.WorldPosition, normalize(input.WorldNormal), lightDir);

        float3 halfDir = normalize(viewDir + lightDir);
        float nDotH = saturate(dot(normal, halfDir));
        float vDotH = saturate(dot(viewDir, halfDir));
        float3 fresnel = FresnelSchlick(vDotH, f0);
        float3 specular = DistributionGGX(nDotH, roughness) * GeometrySmith(nDotV, nDotL, roughness) * fresnel / max(4.0 * nDotV * nDotL, 1e-4);
        float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * baseColor.rgb / PI;
        direct += (diffuse + specular) * light.ColorIntensity.rgb * light.ColorIntensity.a * attenuation * nDotL;
    }

    float occlusion = lerp(1.0, OcclusionTexture.Sample(OcclusionSampler, input.TexCoord).r, material.OcclusionStrength);
    float3 ambient = lighting.AmbientColor.rgb * baseColor.rgb * lerp(1.0, 0.5, metallic) * occlusion;
    float3 emissive = SrgbToLinear(EmissiveTexture.Sample(EmissiveSampler, input.TexCoord).rgb) * material.EmissiveFactorAlphaCutoff.xyz;

    float3 color = direct + ambient + emissive;

    // Simple exposure-preserving tone map before display encoding.
    color = color / (1.0 + color);
    return float4(LinearToSrgb(color), baseColor.a);
}
