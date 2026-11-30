#pragma once

// GPU side of a material that follows the Standard.slang binding layout:
//   set 0 (space0): b0 params, t1..t5 textures, s6..s10 samplers
//   set 1 (space1): b0 camera
//   root constants (space2): NRIObjectConstants
// Any custom material shader must declare the same layout.

#include "Engine/Core/Object.hpp"
#include "Runtime/RHI/NRI/NRIBuffer.hpp"
#include "Runtime/RHI/NRI/NRICamera.hpp"
#include "Runtime/RHI/NRI/NRIPipeline.hpp"
#include "Runtime/RHI/NRI/NRIShader.hpp"
#include "Runtime/RHI/NRI/NRITexture.hpp"
#include "Runtime/RHI/Utils.hpp"
#include <NRI.h>
#include <glm/glm.hpp>
#include <array>

enum : uint32_t
{
    MATERIAL_FLAG_ALPHA_MASK = 1u << 0,
    MATERIAL_FLAG_NORMAL_MAP = 1u << 1,
    MATERIAL_FLAG_DOUBLE_SIDED = 1u << 2,
};

// Must match MaterialParams in Standard.slang.
struct NRIMaterialParams
{
    glm::vec4 BaseColorFactor = glm::vec4(1.0f);
    glm::vec4 EmissiveFactorAlphaCutoff = glm::vec4(0.0f, 0.0f, 0.0f, 0.5f);
    float MetallicFactor = 1.0f;
    float RoughnessFactor = 1.0f;
    float NormalScale = 1.0f;
    float OcclusionStrength = 1.0f;
    uint32_t Flags = 0;
    uint32_t Pad[3] = {};
};
static_assert(sizeof(NRIMaterialParams) == 64, "NRIMaterialParams must match the shader layout");

// Must match ObjectData in Standard.slang. Sent as root constants (128 bytes, the Vulkan minimum guarantee).
struct NRIObjectConstants
{
    glm::mat4 Model = glm::mat4(1.0f);
    glm::mat4 NormalMatrix = glm::mat4(1.0f);
};
static_assert(sizeof(NRIObjectConstants) == 128, "NRIObjectConstants must fit in 128 bytes of root constants");

enum EMaterialTextureSlot : uint32_t
{
    MATERIAL_TEXTURE_BASE_COLOR = 0,
    MATERIAL_TEXTURE_METALLIC_ROUGHNESS,
    MATERIAL_TEXTURE_NORMAL,
    MATERIAL_TEXTURE_OCCLUSION,
    MATERIAL_TEXTURE_EMISSIVE,
    MATERIAL_TEXTURE_COUNT,
};

using NRIMaterialTextures = std::array<SharedPtr<NRITexture>, MATERIAL_TEXTURE_COUNT>;

class NRIStandardMaterial : public Object
{
private:
    static constexpr uint32_t MATERIAL_SET = 0;
    static constexpr uint32_t CAMERA_SET = 1;
    static constexpr uint32_t ROOT_REGISTER_SPACE = 2;
    static constexpr uint32_t TEXTURE_BASE_REGISTER = 1;
    static constexpr uint32_t SAMPLER_BASE_REGISTER = TEXTURE_BASE_REGISTER + MATERIAL_TEXTURE_COUNT;

    nri::CoreInterface& ICore;
    nri::Device* Device = nullptr;
    nri::Format& ColorFormat;
    nri::Format& DepthFormat;

    SharedPtr<NRIShader> VertexShader;
    SharedPtr<NRIShader> FragmentShader;
    SharedPtr<NRICamera> Camera;
    NRIMaterialTextures Textures;
    NRIMaterialParams Params;
    bool bAlphaBlend = false;
    bool bDoubleSided = false;

    NRIBuffer ParamsBuffer;
    nri::Descriptor* ParamsView = nullptr;
    nri::DescriptorPool* DescriptorPool = nullptr;
    nri::DescriptorSet* MaterialSet = nullptr;
    nri::DescriptorSet* CameraSet = nullptr;
    UniquePtr<NRIPipeline> Pipeline;

public:
    NRIStandardMaterial(nri::CoreInterface& core, nri::Device* device, nri::Format& colorFormat, nri::Format& depthFormat)
        : ICore(core), Device(device), ColorFormat(colorFormat), DepthFormat(depthFormat), ParamsBuffer(core, device)
    {
    }

    ~NRIStandardMaterial() override { Deinit(); }

    // Every texture slot must be set (use 1x1 default textures for unused slots).
    bool Init(SharedPtr<NRICamera> camera, SharedPtr<NRIShader> vertexShader, SharedPtr<NRIShader> fragmentShader,
        const NRIMaterialParams& params, const NRIMaterialTextures& textures, bool alphaBlend, bool doubleSided)
    {
        Deinit();
        Camera = camera;
        VertexShader = vertexShader;
        FragmentShader = fragmentShader;
        Params = params;
        Textures = textures;
        bAlphaBlend = alphaBlend;
        bDoubleSided = doubleSided;

        for (const SharedPtr<NRITexture>& texture : Textures)
        {
            if (!texture || !texture->IsValid())
            {
                Logs::Error("NRIStandardMaterial: missing texture");
                return false;
            }
        }

        const uint64_t paramsSize = NRIUtils::GetAlignedSize(sizeof(NRIMaterialParams), 256);
        if (!ParamsBuffer.Init(paramsSize, nri::BufferUsageBits::CONSTANT, nri::MemoryLocation::HOST_UPLOAD) ||
            !ParamsBuffer.Upload(&Params, sizeof(Params), 0))
        {
            Deinit();
            return false;
        }

        nri::BufferViewDesc viewDesc = {};
        viewDesc.buffer = ParamsBuffer.Get();
        viewDesc.type = nri::BufferView::CONSTANT_BUFFER;
        viewDesc.size = paramsSize;
        if (ICore.CreateBufferView(viewDesc, ParamsView) != nri::Result::SUCCESS)
        {
            Deinit();
            return false;
        }

        if (!CreatePipelineAndSets())
        {
            Deinit();
            return false;
        }
        return true;
    }

    void Deinit()
    {
        Pipeline = nullptr;
        if (DescriptorPool) { ICore.DestroyDescriptorPool(DescriptorPool); DescriptorPool = nullptr; }
        MaterialSet = nullptr;
        CameraSet = nullptr;
        if (ParamsView) { ICore.DestroyDescriptor(ParamsView); ParamsView = nullptr; }
        ParamsBuffer.Deinit();
        Textures = {};
        Camera = nullptr;
    }

    // Recreates samplers and the pipeline after MSAA / anisotropy changes.
    void UpdatePipeline()
    {
        if (!ParamsView) return;
        if (!CreatePipelineAndSets())
            Logs::Error("NRIStandardMaterial: failed to rebuild pipeline");
    }

    // Textures still waiting for their upload cannot be sampled yet.
    bool IsReady() const
    {
        if (!Pipeline || !MaterialSet) return false;
        for (const SharedPtr<NRITexture>& texture : Textures)
            if (texture->IsDirty()) return false;
        return true;
    }

    bool IsAlphaBlend() const { return bAlphaBlend; }
    const NRIMaterialTextures& GetTextures() const { return Textures; }

    void Bind(nri::CommandBuffer* commandBuffer)
    {
        ICore.CmdSetDescriptorPool(*commandBuffer, *DescriptorPool);
        ICore.CmdSetPipelineLayout(*commandBuffer, nri::BindPoint::GRAPHICS, *Pipeline->PipelineLayout);
        ICore.CmdSetPipeline(*commandBuffer, *Pipeline->Pipeline);

        nri::SetDescriptorSetDesc materialSet = {};
        materialSet.setIndex = MATERIAL_SET;
        materialSet.descriptorSet = MaterialSet;
        ICore.CmdSetDescriptorSet(*commandBuffer, materialSet);

        nri::SetDescriptorSetDesc cameraSet = {};
        cameraSet.setIndex = CAMERA_SET;
        cameraSet.descriptorSet = CameraSet;
        ICore.CmdSetDescriptorSet(*commandBuffer, cameraSet);
    }

    // Call after Bind(): root constants belong to the bound pipeline layout.
    void SetObjectConstants(nri::CommandBuffer* commandBuffer, const NRIObjectConstants& constants)
    {
        nri::SetRootConstantsDesc desc = {};
        desc.rootConstantIndex = 0;
        desc.data = &constants;
        desc.size = sizeof(constants);
        ICore.CmdSetRootConstants(*commandBuffer, desc);
    }

private:
    bool CreatePipelineAndSets()
    {
        for (const SharedPtr<NRITexture>& texture : Textures)
            texture->UpdateSampler();

        std::array<nri::DescriptorRangeDesc, 3> materialRanges = {};
        materialRanges[0].baseRegisterIndex = 0;
        materialRanges[0].descriptorNum = 1;
        materialRanges[0].descriptorType = nri::DescriptorType::CONSTANT_BUFFER;
        materialRanges[0].shaderStages = nri::StageBits::FRAGMENT_SHADER;

        materialRanges[1].baseRegisterIndex = TEXTURE_BASE_REGISTER;
        materialRanges[1].descriptorNum = MATERIAL_TEXTURE_COUNT;
        materialRanges[1].descriptorType = nri::DescriptorType::TEXTURE;
        materialRanges[1].shaderStages = nri::StageBits::FRAGMENT_SHADER;

        materialRanges[2].baseRegisterIndex = SAMPLER_BASE_REGISTER;
        materialRanges[2].descriptorNum = MATERIAL_TEXTURE_COUNT;
        materialRanges[2].descriptorType = nri::DescriptorType::SAMPLER;
        materialRanges[2].shaderStages = nri::StageBits::FRAGMENT_SHADER;

        nri::DescriptorRangeDesc cameraRange = {};
        cameraRange.baseRegisterIndex = 0;
        cameraRange.descriptorNum = 1;
        cameraRange.descriptorType = nri::DescriptorType::CONSTANT_BUFFER;
        cameraRange.shaderStages = nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;

        std::vector<nri::DescriptorSetDesc> sets(2);
        sets[MATERIAL_SET].registerSpace = 0;
        sets[MATERIAL_SET].ranges = materialRanges.data();
        sets[MATERIAL_SET].rangeNum = (uint32_t)materialRanges.size();
        sets[CAMERA_SET].registerSpace = 1;
        sets[CAMERA_SET].ranges = &cameraRange;
        sets[CAMERA_SET].rangeNum = 1;

        NRIPipelineOptions options;
        options.CullMode = bDoubleSided ? nri::CullMode::NONE : nri::CullMode::BACK;
        options.bAlphaBlend = bAlphaBlend;
        options.RootRegisterSpace = ROOT_REGISTER_SPACE;
        options.RootConstants.push_back({ 0, (uint32_t)sizeof(NRIObjectConstants), nri::StageBits::VERTEX_SHADER });

        Pipeline = MakeUnique<NRIPipeline>(ICore, Device, ColorFormat, DepthFormat);
        if (!Pipeline->Init(VertexShader, FragmentShader, sets, options))
        {
            Pipeline = nullptr;
            return false;
        }

        if (DescriptorPool) { ICore.DestroyDescriptorPool(DescriptorPool); DescriptorPool = nullptr; }
        MaterialSet = nullptr;
        CameraSet = nullptr;

        nri::DescriptorPoolDesc poolDesc = {};
        poolDesc.descriptorSetMaxNum = 2;
        poolDesc.constantBufferMaxNum = 2;
        poolDesc.textureMaxNum = MATERIAL_TEXTURE_COUNT;
        poolDesc.samplerMaxNum = MATERIAL_TEXTURE_COUNT;
        if (ICore.CreateDescriptorPool(*Device, poolDesc, DescriptorPool) != nri::Result::SUCCESS)
            return false;

        if (ICore.AllocateDescriptorSets(*DescriptorPool, *Pipeline->PipelineLayout, MATERIAL_SET, &MaterialSet, 1, 0) != nri::Result::SUCCESS ||
            ICore.AllocateDescriptorSets(*DescriptorPool, *Pipeline->PipelineLayout, CAMERA_SET, &CameraSet, 1, 0) != nri::Result::SUCCESS)
            return false;

        std::array<nri::Descriptor*, MATERIAL_TEXTURE_COUNT> views = {};
        std::array<nri::Descriptor*, MATERIAL_TEXTURE_COUNT> samplers = {};
        for (uint32_t i = 0; i < MATERIAL_TEXTURE_COUNT; ++i)
        {
            views[i] = Textures[i]->TextureView;
            samplers[i] = Textures[i]->Sampler;
        }
        nri::Descriptor* cameraView = Camera->CameraBufferDescriptor;

        std::array<nri::UpdateDescriptorRangeDesc, 4> updates = {};
        updates[0] = { MaterialSet, 0, 0, (const nri::Descriptor* const*)&ParamsView, 1 };
        updates[1] = { MaterialSet, 1, 0, views.data(), MATERIAL_TEXTURE_COUNT };
        updates[2] = { MaterialSet, 2, 0, samplers.data(), MATERIAL_TEXTURE_COUNT };
        updates[3] = { CameraSet, 0, 0, (const nri::Descriptor* const*)&cameraView, 1 };
        ICore.UpdateDescriptorRanges(updates.data(), (uint32_t)updates.size());
        return true;
    }
};
