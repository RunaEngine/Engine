#pragma once

// Depth texture rendered from a light and sampled with a comparison sampler (hardware PCF).
// Tracks its own state, so BeginPass/EndPass only issue the barriers that are needed.

#include "Engine/Core/Object.hpp"
#include "Runtime/Utils/Logs.hpp"
#include <NRI.h>
#include <Extensions/NRIHelper.h>
#include <vector>

class NRIShadowMap : public Object
{
private:
    nri::CoreInterface& ICore;
    nri::HelperInterface& IHelper;
    nri::Device* Device = nullptr;
    std::vector<nri::Memory*> Memory;
    nri::AccessLayoutStage CurrentState = { nri::AccessBits::NONE, nri::Layout::UNDEFINED, nri::StageBits::NONE };

public:
    static constexpr nri::Format FORMAT = nri::Format::D32_SFLOAT;

    nri::Texture* Texture = nullptr;
    nri::Descriptor* DepthAttachment = nullptr;
    nri::Descriptor* ShaderResource = nullptr;
    nri::Descriptor* ComparisonSampler = nullptr;
    uint32_t Size = 0;

    NRIShadowMap(nri::CoreInterface& core, nri::HelperInterface& helper, nri::Device* device)
        : ICore(core), IHelper(helper), Device(device) {}

    ~NRIShadowMap() override { Deinit(); }

    bool Init(uint32_t size)
    {
        Deinit();
        Size = size;

        nri::TextureDesc desc = {};
        desc.type = nri::TextureType::TEXTURE_2D;
        desc.usage = nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT | nri::TextureUsageBits::SHADER_RESOURCE;
        desc.format = FORMAT;
        desc.width = (nri::Dim_t)size;
        desc.height = (nri::Dim_t)size;
        desc.mipNum = 1;
        desc.layerNum = 1;
        desc.sampleNum = 1;
        desc.optimizedClearValue.depthStencil = { 1.0f, 0 };
        if (ICore.CreateTexture(*Device, desc, Texture) != nri::Result::SUCCESS)
            return Fail("texture");

        nri::ResourceGroupDesc group = {};
        group.memoryLocation = nri::MemoryLocation::DEVICE;
        group.textureNum = 1;
        group.textures = &Texture;
        Memory.resize(IHelper.CalculateAllocationNumber(*Device, group), nullptr);
        if (IHelper.AllocateAndBindMemory(*Device, group, Memory.data()) != nri::Result::SUCCESS)
            return Fail("memory");

        nri::TextureViewDesc attachment = {};
        attachment.texture = Texture;
        attachment.type = nri::TextureView::DEPTH_STENCIL_ATTACHMENT;
        attachment.format = FORMAT;
        attachment.mipNum = 1;
        attachment.layerNum = 1;
        attachment.planes = nri::PlaneBits::DEPTH;
        if (ICore.CreateTextureView(attachment, DepthAttachment) != nri::Result::SUCCESS)
            return Fail("attachment view");

        nri::TextureViewDesc srv = attachment;
        srv.type = nri::TextureView::TEXTURE;
        if (ICore.CreateTextureView(srv, ShaderResource) != nri::Result::SUCCESS)
            return Fail("shader resource view");

        // result = (reference <= stored depth): 1 = lit
        nri::SamplerDesc sampler = {};
        sampler.addressModes = { nri::AddressMode::CLAMP_TO_EDGE, nri::AddressMode::CLAMP_TO_EDGE, nri::AddressMode::CLAMP_TO_EDGE };
        sampler.filters.min = nri::Filter::LINEAR;
        sampler.filters.mag = nri::Filter::LINEAR;
        sampler.filters.mip = nri::Filter::NEAREST;
        sampler.compareOp = nri::CompareOp::LESS_EQUAL;
        if (ICore.CreateSampler(*Device, sampler, ComparisonSampler) != nri::Result::SUCCESS)
            return Fail("sampler");

        CurrentState = { nri::AccessBits::NONE, nri::Layout::UNDEFINED, nri::StageBits::NONE };
        return true;
    }

    void Deinit()
    {
        if (ComparisonSampler) { ICore.DestroyDescriptor(ComparisonSampler); ComparisonSampler = nullptr; }
        if (ShaderResource) { ICore.DestroyDescriptor(ShaderResource); ShaderResource = nullptr; }
        if (DepthAttachment) { ICore.DestroyDescriptor(DepthAttachment); DepthAttachment = nullptr; }
        if (Texture) { ICore.DestroyTexture(Texture); Texture = nullptr; }
        for (nri::Memory* m : Memory) if (m) ICore.FreeMemory(m);
        Memory.clear();
        Size = 0;
    }

    // Transitions to depth attachment, begins rendering with a cleared depth, sets viewport and scissor.
    void BeginPass(nri::CommandBuffer* cmd)
    {
        Transition(cmd, { nri::AccessBits::DEPTH_STENCIL_ATTACHMENT_WRITE, nri::Layout::DEPTH_STENCIL_ATTACHMENT, nri::StageBits::DEPTH_STENCIL_ATTACHMENT });

        nri::AttachmentDesc depth = {};
        depth.descriptor = DepthAttachment;
        depth.clearValue.depthStencil = { 1.0f, 0 };
        depth.loadOp = nri::LoadOp::CLEAR;
        depth.storeOp = nri::StoreOp::STORE;

        nri::RenderingDesc rendering = {};
        rendering.depth = depth;
        ICore.CmdBeginRendering(*cmd, rendering);

        nri::Viewport viewport = { 0.0f, 0.0f, (float)Size, (float)Size, 0.0f, 1.0f };
        ICore.CmdSetViewports(*cmd, &viewport, 1);
        nri::Rect scissor = { 0, 0, (nri::Dim_t)Size, (nri::Dim_t)Size };
        ICore.CmdSetScissors(*cmd, &scissor, 1);
    }

    // Ends rendering and makes the map readable by fragment shaders.
    void EndPass(nri::CommandBuffer* cmd)
    {
        ICore.CmdEndRendering(*cmd);
        Transition(cmd, { nri::AccessBits::SHADER_RESOURCE, nri::Layout::SHADER_RESOURCE, nri::StageBits::FRAGMENT_SHADER });
    }

    // For frames without shadows: the map must still be in a readable layout because materials bind it.
    void MakeReadable(nri::CommandBuffer* cmd)
    {
        if (CurrentState.layout == nri::Layout::SHADER_RESOURCE) return;
        BeginPass(cmd);
        EndPass(cmd);
    }

private:
    void Transition(nri::CommandBuffer* cmd, const nri::AccessLayoutStage& after)
    {
        nri::TextureBarrierDesc barrier = {};
        barrier.texture = Texture;
        barrier.before = CurrentState;
        barrier.after = after;
        barrier.mipNum = 1;
        barrier.layerNum = 1;
        barrier.planes = nri::PlaneBits::DEPTH;

        nri::BarrierDesc desc = {};
        desc.textures = &barrier;
        desc.textureNum = 1;
        ICore.CmdBarrier(*cmd, desc);
        CurrentState = after;
    }

    bool Fail(const char* what)
    {
        Logs::Error("NRIShadowMap: failed to create %s", what);
        Deinit();
        return false;
    }
};
