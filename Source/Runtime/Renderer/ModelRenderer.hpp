#pragma once

// Creates GPU resources for AssetDocuments and draws them.
//   - one vertex/index buffer per MeshData, one NRIStandardMaterial per MaterialData
//   - per frame: BeginFrame(objects, lights) -> RecordShadowPass (before the main pass) -> RecordMainPass
//   - every node with a mesh is drawn with its own world matrix (root constants)
//   - opaque and alpha-masked submeshes first, alpha-blended ones last (not sorted by depth yet)
//   - the first directional light with shadows enabled gets a shadow map that follows the camera
// Until the RHI has backend-independent interfaces, this module talks to the NRI classes directly.

#include "Engine/Core/Object.hpp"
#include "Runtime/Asset/AssetDocument.hpp"
#include "Runtime/Asset/Ktx2Decoder.hpp"
#include "Runtime/RHI/RHI.hpp"
#include "Runtime/RHI/NRI/NRIFrameResources.hpp"
#include "Runtime/RHI/NRI/NRIShader.hpp"
#include "Runtime/RHI/NRI/NRIStandardMaterial.hpp"
#include "Runtime/RHI/NRI/NRITexture.hpp"
#include "Runtime/RHI/NRI/NRIVertexBuffer.hpp"
#include "Runtime/Utils/System.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct RenderModel
{
    SharedPtr<const AssetDocument> Document;
    std::vector<SharedPtr<NRIVertexBuffer>> Meshes;                 // per MeshData (null if empty)
    std::vector<SharedPtr<NRIStandardMaterial>> Materials;          // per MaterialData (null if it failed)
    SharedPtr<NRIStandardMaterial> DefaultMaterial;                 // submeshes without a material
};

// One model instance to draw this frame.
struct RenderObject
{
    const RenderModel* Model = nullptr;
    glm::mat4 World = glm::mat4(1.0f);                              // applied on top of the node hierarchy
};

struct RenderLight
{
    ELightType Type = ELightType::Point;
    glm::vec3 Position = glm::vec3(0.0f);
    glm::vec3 Direction = glm::vec3(0.0f, -1.0f, 0.0f);             // direction the light travels
    glm::vec3 Color = glm::vec3(1.0f);
    float Intensity = 1.0f;
    float Range = 0.0f;
    float InnerConeAngle = 0.0f;
    float OuterConeAngle = 0.7853981634f;
    bool bCastShadows = true;
};

struct RenderSettings
{
    glm::vec3 AmbientColor = glm::vec3(0.12f, 0.13f, 0.16f);
    bool bShadows = true;
    float ShadowDistance = 40.0f;       // diameter of the shadowed area in front of the camera, in meters
    float ShadowDepthBias = 0.0005f;    // in shadow-map depth units
    float ShadowNormalOffset = 1.5f;    // in shadow-map texels, converted to world units
};

class ModelRenderer : public Object
{
private:
    struct ShaderPair
    {
        SharedPtr<NRIShader> Vertex;
        SharedPtr<NRIShader> Fragment;
    };

    RHI& Rhi;
    std::map<std::string, ShaderPair, std::less<>> Shaders;
    std::vector<std::weak_ptr<NRITexture>> Textures;                // everything created here, for upload barriers
    std::vector<std::weak_ptr<NRIStandardMaterial>> Materials;      // for pipeline rebuilds
    SharedPtr<NRITexture> WhiteTexture;
    SharedPtr<NRITexture> FlatNormalTexture;
    bool bSupportsBC7 = false;

    static constexpr uint32_t SHADOW_MAP_SIZE = 2048;
    SharedPtr<NRIFrameResources> Frame;
    SharedPtr<NRIShader> ShadowShader;
    UniquePtr<NRIPipeline> ShadowPipeline;

    std::vector<RenderObject> FrameObjects;
    bool bShadowThisFrame = false;
    glm::mat4 ShadowViewProj = glm::mat4(1.0f);
    bool bWarnedLightLimit = false;

public:
    RenderSettings Settings;

    explicit ModelRenderer(RHI& rhi) : Rhi(rhi) {}
    ~ModelRenderer() override = default;

    bool Init()
    {
        const nri::FormatSupportBits bc7 = Rhi.ICore.GetFormatSupport(*Rhi.Device.Get(), nri::Format::BC7_RGBA_UNORM);
        bSupportsBC7 = ((uint32_t)bc7 & (uint32_t)nri::FormatSupportBits::TEXTURE) != 0;
        if (!bSupportsBC7)
            Logs::Log("ModelRenderer: BC7 not supported, KTX2 textures are transcoded to RGBA8");

        const uint8_t white[4] = { 255, 255, 255, 255 };
        const uint8_t flatNormal[4] = { 128, 128, 255, 255 };
        WhiteTexture = CreateTexture();
        FlatNormalTexture = CreateTexture();
        if (!WhiteTexture->InitFromPixels(white, 1, 1) || !FlatNormalTexture->InitFromPixels(flatNormal, 1, 1))
            return false;

        Frame = MakeShared<NRIFrameResources>(Rhi.ICore, Rhi.IHelper, Rhi.Device.Get());
        if (!Frame->Init(Rhi.GCamera, SHADOW_MAP_SIZE))
        {
            Logs::Error("ModelRenderer: failed to create frame resources");
            return false;
        }
        if (!CreateShadowPipeline())
            return false;

        return GetShaders(std::string(DEFAULT_MATERIAL_SHADER)) != nullptr;
    }

    // Stores this frame's objects and uploads the lights (and the shadow camera). Call before RecordShadowPass.
    void BeginFrame(std::vector<RenderObject> objects, const std::vector<RenderLight>& lights)
    {
        FrameObjects = std::move(objects);

        NRILightBufferData data;
        data.AmbientColor = glm::vec4(Settings.AmbientColor, 0.0f);

        int32_t shadowLight = -1;
        uint32_t count = 0;
        for (const RenderLight& light : lights)
        {
            if (count == MAX_LIGHTS)
            {
                if (!bWarnedLightLimit) Logs::Error("ModelRenderer: more than %u lights, the rest are ignored", MAX_LIGHTS);
                bWarnedLightLimit = true;
                break;
            }
            NRILight& gpu = data.Lights[count];
            const uint32_t type = light.Type == ELightType::Directional ? GPU_LIGHT_DIRECTIONAL
                : light.Type == ELightType::Spot ? GPU_LIGHT_SPOT : GPU_LIGHT_POINT;
            const glm::vec3 direction = glm::length(light.Direction) > 0.0f ? glm::normalize(light.Direction) : glm::vec3(0, -1, 0);
            gpu.PositionRange = glm::vec4(light.Position, light.Range);
            gpu.DirectionType = glm::vec4(direction, (float)type);
            gpu.ColorIntensity = glm::vec4(light.Color, light.Intensity);
            gpu.SpotShadow = glm::vec4(std::cos(light.InnerConeAngle), std::cos(light.OuterConeAngle), 0.0f, 0.0f);

            if (shadowLight < 0 && Settings.bShadows && light.bCastShadows && light.Type == ELightType::Directional)
            {
                shadowLight = (int32_t)count;
                gpu.SpotShadow.z = 1.0f;
                ShadowViewProj = ComputeDirectionalShadow(direction);
            }
            count++;
        }

        bShadowThisFrame = shadowLight >= 0;
        data.Info[0] = count;
        data.Info[1] = bShadowThisFrame ? 1u : 0u;
        data.ShadowViewProj = ShadowViewProj;
        const float texelWorld = Settings.ShadowDistance / (float)SHADOW_MAP_SIZE;
        data.ShadowParams = glm::vec4(1.0f / (float)SHADOW_MAP_SIZE, Settings.ShadowDepthBias, texelWorld * Settings.ShadowNormalOffset, 0.0f);
        Frame->UpdateLights(data);
    }

    // Outside any render pass (RHI::OnPreRender).
    void RecordShadowPass(nri::CommandBuffer* cmd)
    {
        NRIShadowMap& shadowMap = Frame->ShadowMap;
        if (!bShadowThisFrame || !ShadowPipeline)
        {
            shadowMap.MakeReadable(cmd);
            return;
        }

        shadowMap.BeginPass(cmd);
        Rhi.ICore.CmdSetPipelineLayout(*cmd, nri::BindPoint::GRAPHICS, *ShadowPipeline->PipelineLayout);
        Rhi.ICore.CmdSetPipeline(*cmd, *ShadowPipeline->Pipeline);

        struct { glm::mat4 Model; glm::mat4 LightViewProj; } constants;
        constants.LightViewProj = ShadowViewProj;

        for (const RenderObject& object : FrameObjects)
        {
            ForEachMeshNode(object, [&](const glm::mat4& world, const NRIVertexBuffer& buffer, const MeshData& mesh)
            {
                constants.Model = world;
                nri::SetRootConstantsDesc root = {};
                root.data = &constants;
                root.size = sizeof(constants);
                Rhi.ICore.CmdSetRootConstants(*cmd, root);
                BindBuffers(cmd, buffer);

                for (const SubMesh& sub : mesh.SubMeshes)
                {
                    const NRIStandardMaterial* material = ResolveMaterial(*object.Model, sub);
                    if (material && material->IsAlphaBlend()) continue; // transparent surfaces do not cast shadows
                    nri::DrawIndexedDesc draw = {};
                    draw.indexNum = sub.IndexCount;
                    draw.instanceNum = 1;
                    draw.baseIndex = sub.IndexOffset;
                    Rhi.ICore.CmdDrawIndexed(*cmd, draw);
                }
            });
        }
        shadowMap.EndPass(cmd);
    }

    // Inside the main render pass (RHI::OnRender).
    void RecordMainPass(nri::CommandBuffer* cmd)
    {
        for (bool alphaBlendPass : { false, true })
            for (const RenderObject& object : FrameObjects)
                DrawPass(cmd, object, alphaBlendPass);
    }

    SharedPtr<RenderModel> CreateModel(SharedPtr<const AssetDocument> doc)
    {
        if (!doc) return nullptr;

        auto model = MakeShared<RenderModel>();
        model->Document = doc;

        model->Meshes.resize(doc->Meshes.size());
        for (size_t i = 0; i < doc->Meshes.size(); ++i)
        {
            const MeshData& mesh = doc->Meshes[i];
            if (mesh.Vertices.empty() || mesh.Indices.empty()) continue;

            std::vector<NRIVertex> vertices(mesh.Vertices.size());
            for (size_t v = 0; v < mesh.Vertices.size(); ++v)
            {
                vertices[v].Position = mesh.Vertices[v].Position;
                vertices[v].Normal = mesh.Vertices[v].Normal;
                vertices[v].TexCoord = mesh.Vertices[v].TexCoord;
            }

            auto buffer = MakeShared<NRIVertexBuffer>(Rhi.ICore, Rhi.Device.Get());
            if (!buffer->Init(vertices, mesh.Indices))
            {
                Logs::Error("ModelRenderer: failed to create buffers for mesh '%s'", mesh.Name.c_str());
                continue;
            }
            model->Meshes[i] = buffer;
        }

        std::vector<SharedPtr<NRITexture>> textures(doc->Textures.size());
        for (size_t i = 0; i < doc->Textures.size(); ++i)
            textures[i] = LoadTexture(*doc, (int32_t)i);

        model->Materials.resize(doc->Materials.size());
        for (size_t i = 0; i < doc->Materials.size(); ++i)
            model->Materials[i] = CreateMaterial(doc->Materials[i], textures);

        model->DefaultMaterial = CreateMaterial(MaterialData(), textures);
        return model;
    }

    // Before CmdCopyStreamedData: textures waiting for upload go to COPY_DESTINATION.
    void RecordUploadBarriers(nri::CommandBuffer* cmd)
    {
        ForEachTexture([&](NRITexture& texture) { texture.PrepareUploadBarrier(cmd); });
    }

    // After CmdCopyStreamedData: uploaded textures become shader resources.
    void RecordBarriers(nri::CommandBuffer* cmd)
    {
        // Textures created here upload their full mip chain, so no GPU mipmap pass is needed.
        ForEachTexture([&](NRITexture& texture) { texture.Barrier(cmd); });
    }

    // MSAA / anisotropy changed: rebuild pipelines and samplers.
    void OnGraphicsSettingsChanged()
    {
        std::erase_if(Materials, [](const std::weak_ptr<NRIStandardMaterial>& m) { return m.expired(); });
        for (auto& weak : Materials)
            if (auto material = weak.lock()) material->UpdatePipeline();
    }

    const SharedPtr<NRIFrameResources>& GetFrameResources() const { return Frame; }

private:
    SharedPtr<NRITexture> CreateTexture()
    {
        auto texture = MakeShared<NRITexture>(Rhi.ICore, Rhi.IHelper, Rhi.IStreamer, Rhi.Streamer, &Rhi.StreamerCopyBatch, Rhi.Device.Get());
        Textures.push_back(texture);
        return texture;
    }

    template <typename Fn>
    void ForEachTexture(Fn&& fn)
    {
        std::erase_if(Textures, [](const std::weak_ptr<NRITexture>& t) { return t.expired(); });
        for (auto& weak : Textures)
            if (auto texture = weak.lock()) fn(*texture);
    }

    const ShaderPair* GetShaders(const std::string& shaderPath)
    {
        if (auto it = Shaders.find(shaderPath); it != Shaders.end())
            return &it->second;

        const std::filesystem::path fullPath = GetBaseDir() / "Resources" / shaderPath;
        ShaderPair pair;
        pair.Vertex = MakeShared<NRIShader>(Rhi.ICore, Rhi.Device.Get());
        pair.Fragment = MakeShared<NRIShader>(Rhi.ICore, Rhi.Device.Get());
        if (!pair.Vertex->Init(fullPath, SLANG_STAGE_VERTEX) || !pair.Fragment->Init(fullPath, SLANG_STAGE_FRAGMENT))
        {
            Logs::Error("ModelRenderer: failed to compile material shader %s", fullPath.string().c_str());
            return nullptr;
        }
        return &Shaders.emplace(shaderPath, std::move(pair)).first->second;
    }

    static nri::AddressMode ToAddressMode(int wrap)
    {
        if (wrap == SamplerData::CLAMP_TO_EDGE) return nri::AddressMode::CLAMP_TO_EDGE;
        if (wrap == SamplerData::MIRRORED_REPEAT) return nri::AddressMode::MIRRORED_REPEAT;
        return nri::AddressMode::REPEAT;
    }

    SharedPtr<NRITexture> LoadTexture(const AssetDocument& doc, int32_t textureIndex)
    {
        const TextureData& textureData = doc.Textures[textureIndex];

        SamplerData sampler;
        if (textureData.SamplerIndex >= 0) sampler = doc.Samplers[textureData.SamplerIndex];
        const nri::AddressMode addressU = ToAddressMode(sampler.WrapS);
        const nri::AddressMode addressV = ToAddressMode(sampler.WrapT);
        const nri::Filter filter = sampler.MagFilter == SamplerData::NEAREST ? nri::Filter::NEAREST : nri::Filter::LINEAR;
        const bool mipmaps = sampler.MinFilter == 0 || sampler.MinFilter >= SamplerData::NEAREST_MIPMAP_NEAREST;

        // KTX2 (KHR_texture_basisu) first; the regular source is the fallback.
        if (textureData.BasisuImageIndex >= 0)
        {
            std::vector<uint8_t> bytes;
            const ImageData& image = doc.Images[textureData.BasisuImageIndex];
            if (GetImageBytes(doc, image, bytes))
            {
                DecodedTexture decoded;
                std::string error;
                if (Ktx2Decoder::Decode(bytes.data(), bytes.size(), bSupportsBC7, decoded, error))
                {
                    std::vector<NRITextureMip> mips;
                    // Without mip filtering only the top level is uploaded.
                    const size_t mipCount = mipmaps ? decoded.Mips.size() : 1;
                    for (size_t i = 0; i < mipCount; ++i)
                    {
                        const TextureMip& m = decoded.Mips[i];
                        mips.push_back({ m.Data.data(), m.Width, m.Height, m.RowPitch, m.SlicePitch });
                    }
                    const nri::Format format = decoded.Format == ETexturePixelFormat::BC7 ? nri::Format::BC7_RGBA_UNORM : nri::Format::RGBA8_UNORM;

                    SharedPtr<NRITexture> texture = CreateTexture();
                    if (texture->InitFromMips(format, decoded.Width, decoded.Height, mips, addressU, addressV, filter))
                        return texture;
                }
                else
                {
                    Logs::Error("ModelRenderer: texture '%s': %s", textureData.Name.c_str(), error.c_str());
                }
            }
            if (textureData.ImageIndex < 0) return nullptr;
            Logs::Log("ModelRenderer: texture '%s' falls back to its PNG/JPEG source", textureData.Name.c_str());
        }

        if (textureData.ImageIndex < 0)
        {
            Logs::Error("ModelRenderer: texture '%s' has no image", textureData.Name.c_str());
            return nullptr;
        }

        std::vector<uint8_t> bytes;
        if (!GetImageBytes(doc, doc.Images[textureData.ImageIndex], bytes)) return nullptr;
        SharedPtr<NRITexture> texture = CreateTexture();
        if (!texture->InitFromMemory(bytes.data(), bytes.size(), addressU, addressV, filter, mipmaps))
            return nullptr;
        return texture;
    }

    static bool GetImageBytes(const AssetDocument& doc, const ImageData& image, std::vector<uint8_t>& out)
    {
        if (image.IsEmbedded())
        {
            out = image.Data;
            return true;
        }
        const std::filesystem::path path = doc.SourceDirectory / image.Uri;
        if (ReadBinaryFile(path, out)) return true;
        Logs::Error("ModelRenderer: cannot read image %s", path.string().c_str());
        return false;
    }

    SharedPtr<NRIStandardMaterial> CreateMaterial(const MaterialData& data, const std::vector<SharedPtr<NRITexture>>& textures)
    {
        const ShaderPair* shaders = GetShaders(data.Shader);
        if (!shaders)
        {
            Logs::Error("ModelRenderer: material '%s' falls back to %s", data.Name.c_str(), std::string(DEFAULT_MATERIAL_SHADER).c_str());
            shaders = GetShaders(std::string(DEFAULT_MATERIAL_SHADER));
            if (!shaders) return nullptr;
        }

        auto resolve = [&](const TextureRef& ref, const SharedPtr<NRITexture>& fallback) -> SharedPtr<NRITexture>
        {
            if (!ref.IsSet()) return fallback;
            if (ref.TexCoord != 0)
                Logs::Error("ModelRenderer: material '%s' uses TEXCOORD_%u; only TEXCOORD_0 is supported", data.Name.c_str(), ref.TexCoord);
            const SharedPtr<NRITexture>& texture = textures[ref.TextureIndex];
            return texture ? texture : fallback;
        };

        NRIMaterialTextures slots;
        slots[MATERIAL_TEXTURE_BASE_COLOR] = resolve(data.BaseColorTexture, WhiteTexture);
        slots[MATERIAL_TEXTURE_METALLIC_ROUGHNESS] = resolve(data.MetallicRoughnessTexture, WhiteTexture);
        slots[MATERIAL_TEXTURE_NORMAL] = resolve(data.NormalTexture, FlatNormalTexture);
        slots[MATERIAL_TEXTURE_OCCLUSION] = resolve(data.OcclusionTexture, WhiteTexture);
        slots[MATERIAL_TEXTURE_EMISSIVE] = resolve(data.EmissiveTexture, WhiteTexture);

        NRIMaterialParams params;
        params.BaseColorFactor = data.BaseColorFactor;
        params.EmissiveFactorAlphaCutoff = glm::vec4(data.EmissiveFactor, data.AlphaCutoff);
        params.MetallicFactor = data.MetallicFactor;
        params.RoughnessFactor = data.RoughnessFactor;
        params.NormalScale = data.NormalTexture.IsSet() ? data.NormalTexture.Scale : 1.0f;
        params.OcclusionStrength = data.OcclusionTexture.IsSet() ? data.OcclusionTexture.Scale : 0.0f;
        if (data.AlphaMode == EAlphaMode::Mask) params.Flags |= MATERIAL_FLAG_ALPHA_MASK;
        if (slots[MATERIAL_TEXTURE_NORMAL] != FlatNormalTexture) params.Flags |= MATERIAL_FLAG_NORMAL_MAP;
        if (data.DoubleSided) params.Flags |= MATERIAL_FLAG_DOUBLE_SIDED;

        auto material = MakeShared<NRIStandardMaterial>(Rhi.ICore, Rhi.Device.Get(), Rhi.SwapChainFormat, Rhi.DepthFormat);
        if (!material->Init(Frame, shaders->Vertex, shaders->Fragment, params, slots,
                data.AlphaMode == EAlphaMode::Blend, data.DoubleSided))
        {
            Logs::Error("ModelRenderer: failed to create material '%s'", data.Name.c_str());
            return nullptr;
        }
        Materials.push_back(material);
        return material;
    }

    template <typename Fn>
    static void ForEachMeshNode(const RenderObject& object, Fn&& fn)
    {
        const RenderModel& model = *object.Model;
        const AssetDocument& doc = *model.Document;
        const SceneData* scene = doc.GetDefaultScene();
        if (!scene) return;

        doc.ForEachNode(*scene, [&](const NodeData& node, const glm::mat4& nodeWorld)
        {
            if (node.MeshIndex < 0) return;
            const SharedPtr<NRIVertexBuffer>& buffer = model.Meshes[node.MeshIndex];
            if (!buffer) return;
            fn(object.World * nodeWorld, *buffer, doc.Meshes[node.MeshIndex]);
        });
    }

    static NRIStandardMaterial* ResolveMaterial(const RenderModel& model, const SubMesh& sub)
    {
        NRIStandardMaterial* material = sub.MaterialIndex >= 0 ? model.Materials[sub.MaterialIndex].get() : nullptr;
        return material ? material : model.DefaultMaterial.get();
    }

    void BindBuffers(nri::CommandBuffer* cmd, const NRIVertexBuffer& buffer)
    {
        nri::VertexBufferDesc vbDesc = {};
        vbDesc.buffer = buffer.Buffer.Get();
        vbDesc.offset = buffer.VertexOffset;
        vbDesc.stride = sizeof(NRIVertex);
        Rhi.ICore.CmdSetVertexBuffers(*cmd, 0, &vbDesc, 1);
        Rhi.ICore.CmdSetIndexBuffer(*cmd, *buffer.Buffer.Get(), buffer.IndexOffset, nri::IndexType::UINT32);
    }

    void DrawPass(nri::CommandBuffer* cmd, const RenderObject& object, bool alphaBlendPass)
    {
        NRIStandardMaterial* boundMaterial = nullptr;
        ForEachMeshNode(object, [&](const glm::mat4& world, const NRIVertexBuffer& buffer, const MeshData& mesh)
        {
            NRIObjectConstants constants;
            constants.Model = world;
            constants.NormalMatrix = glm::mat4(glm::transpose(glm::inverse(glm::mat3(world))));
            bool constantsSet = false;
            bool buffersSet = false;

            for (const SubMesh& sub : mesh.SubMeshes)
            {
                NRIStandardMaterial* material = ResolveMaterial(*object.Model, sub);
                if (!material || material->IsAlphaBlend() != alphaBlendPass || !material->IsReady()) continue;

                if (material != boundMaterial)
                {
                    material->Bind(cmd);
                    boundMaterial = material;
                    constantsSet = false;
                }
                if (!constantsSet)
                {
                    material->SetObjectConstants(cmd, constants);
                    constantsSet = true;
                }
                if (!buffersSet)
                {
                    BindBuffers(cmd, buffer);
                    buffersSet = true;
                }

                nri::DrawIndexedDesc draw = {};
                draw.indexNum = sub.IndexCount;
                draw.instanceNum = 1;
                draw.baseIndex = sub.IndexOffset;
                Rhi.ICore.CmdDrawIndexed(*cmd, draw);
            }
        });
    }

    bool CreateShadowPipeline()
    {
        ShadowShader = MakeShared<NRIShader>(Rhi.ICore, Rhi.Device.Get());
        if (!ShadowShader->Init(GetBaseDir() / "Resources/Shaders/Shadow.slang", SLANG_STAGE_VERTEX))
            return false;

        NRIPipelineOptions options;
        options.bDepthOnly = true;
        options.CullMode = nri::CullMode::NONE;
        options.SampleNum = 1;
        options.DepthBias = { 0.0f, 0.0f, 2.0f };
        options.RootRegisterSpace = 0;
        options.RootConstants.push_back({ 0, 128, nri::StageBits::VERTEX_SHADER });

        ShadowPipeline = MakeUnique<NRIPipeline>(Rhi.ICore, Rhi.Device.Get(), nri::Format::UNKNOWN, NRIShadowMap::FORMAT);
        if (!ShadowPipeline->Init(ShadowShader, nullptr, {}, options))
        {
            Logs::Error("ModelRenderer: failed to create the shadow pipeline");
            ShadowPipeline = nullptr;
            return false;
        }
        return true;
    }

    // Orthographic light camera covering a sphere in front of the viewer. The center is snapped to whole
    // shadow-map texels in light space so the shadows do not shimmer when the camera moves.
    glm::mat4 ComputeDirectionalShadow(const glm::vec3& direction) const
    {
        const NRICamera& camera = *Rhi.GCamera;
        const float radius = Settings.ShadowDistance * 0.5f;
        const glm::vec3 center = camera.Position + glm::normalize(camera.Orientation) * radius;

        const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::mat4 lightRotation = glm::lookAt(glm::vec3(0.0f), direction, up);

        glm::vec3 centerLS = glm::vec3(lightRotation * glm::vec4(center, 1.0f));
        const float texel = (2.0f * radius) / (float)SHADOW_MAP_SIZE;
        centerLS.x = std::floor(centerLS.x / texel) * texel;
        centerLS.y = std::floor(centerLS.y / texel) * texel;

        // View space looks down -Z; casters up to 2 radii behind the sphere (towards the light) are included.
        const float zNear = -(centerLS.z + radius * 3.0f);
        const float zFar = -(centerLS.z - radius);
        const glm::mat4 projection = glm::orthoRH_ZO(centerLS.x - radius, centerLS.x + radius,
            centerLS.y - radius, centerLS.y + radius, zNear, zFar);
        return projection * lightRotation;
    }

    static bool ReadBinaryFile(const std::filesystem::path& path, std::vector<uint8_t>& out)
    {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        out.resize((size_t)f.tellg());
        f.seekg(0);
        f.read((char*)out.data(), (std::streamsize)out.size());
        return true;
    }
};
