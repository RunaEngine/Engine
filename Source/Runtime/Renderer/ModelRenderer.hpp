#pragma once

// Creates GPU resources for AssetDocuments and draws them.
//   - one vertex/index buffer per MeshData, one NRIStandardMaterial per MaterialData
//   - every node with a mesh is drawn with its own world matrix (root constants)
//   - opaque and alpha-masked submeshes first, alpha-blended ones last (not sorted by depth yet)
// Until the RHI has backend-independent interfaces, this module talks to the NRI classes directly.

#include "Engine/Core/Object.hpp"
#include "Runtime/Asset/AssetDocument.hpp"
#include "Runtime/Asset/Ktx2Decoder.hpp"
#include "Runtime/RHI/RHI.hpp"
#include "Runtime/RHI/NRI/NRIShader.hpp"
#include "Runtime/RHI/NRI/NRIStandardMaterial.hpp"
#include "Runtime/RHI/NRI/NRITexture.hpp"
#include "Runtime/RHI/NRI/NRIVertexBuffer.hpp"
#include "Runtime/Utils/System.hpp"
#include <glm/glm.hpp>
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
    glm::mat4 Transform = glm::mat4(1.0f);                          // applied on top of the node hierarchy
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

public:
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
        return GetShaders(std::string(DEFAULT_MATERIAL_SHADER)) != nullptr;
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

    void Draw(nri::CommandBuffer* cmd, const RenderModel& model)
    {
        DrawPass(cmd, model, false);
        DrawPass(cmd, model, true);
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
        if (!material->Init(Rhi.GCamera, shaders->Vertex, shaders->Fragment, params, slots,
                data.AlphaMode == EAlphaMode::Blend, data.DoubleSided))
        {
            Logs::Error("ModelRenderer: failed to create material '%s'", data.Name.c_str());
            return nullptr;
        }
        Materials.push_back(material);
        return material;
    }

    void DrawPass(nri::CommandBuffer* cmd, const RenderModel& model, bool alphaBlendPass)
    {
        const AssetDocument& doc = *model.Document;
        const SceneData* scene = doc.GetDefaultScene();
        if (!scene) return;

        NRIStandardMaterial* boundMaterial = nullptr;
        doc.ForEachNode(*scene, [&](const NodeData& node, const glm::mat4& nodeWorld)
        {
            if (node.MeshIndex < 0) return;
            const SharedPtr<NRIVertexBuffer>& buffer = model.Meshes[node.MeshIndex];
            if (!buffer) return;

            NRIObjectConstants constants;
            constants.Model = model.Transform * nodeWorld;
            constants.NormalMatrix = glm::mat4(glm::transpose(glm::inverse(glm::mat3(constants.Model))));
            bool constantsSet = false;
            bool buffersSet = false;

            for (const SubMesh& sub : doc.Meshes[node.MeshIndex].SubMeshes)
            {
                NRIStandardMaterial* material = sub.MaterialIndex >= 0 ? model.Materials[sub.MaterialIndex].get() : nullptr;
                if (!material) material = model.DefaultMaterial.get();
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
                    nri::VertexBufferDesc vbDesc = {};
                    vbDesc.buffer = buffer->Buffer.Get();
                    vbDesc.offset = buffer->VertexOffset;
                    vbDesc.stride = sizeof(NRIVertex);
                    Rhi.ICore.CmdSetVertexBuffers(*cmd, 0, &vbDesc, 1);
                    Rhi.ICore.CmdSetIndexBuffer(*cmd, *buffer->Buffer.Get(), buffer->IndexOffset, nri::IndexType::UINT32);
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
