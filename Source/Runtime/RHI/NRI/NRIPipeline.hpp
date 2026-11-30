#pragma once

#include "Engine/Core/Object.hpp"
#include "Runtime/Settings.hpp"
#include "Runtime/RHI/NRI/NRIVertexBuffer.hpp"
#include "Runtime/RHI/NRI/NRIShader.hpp"
#include <NRI.h>
#include <vector>

struct NRIPipelineOptions
{
    nri::CullMode CullMode = nri::CullMode::BACK;
    bool bAlphaBlend = false;                       // premultiplied-free "over" blending, depth test without depth write
    std::vector<nri::RootConstantDesc> RootConstants;
    uint32_t RootRegisterSpace = 0;                 // must differ from every descriptor set's registerSpace
    bool bDepthOnly = false;                        // no color attachment; the fragment shader may be null
    nri::DepthBiasDesc DepthBias = {};
    uint8_t SampleNum = 0;                          // 0 = GUserSettings->MSAACount (main pass), 1 = no MSAA
};

class NRIPipeline : public Object
{
private:
    nri::CoreInterface& ICore;
    nri::Device* Device = nullptr;
    nri::Format ColorFormat = nri::Format::UNKNOWN;
    nri::Format DepthFormat = nri::Format::UNKNOWN;

public:
    nri::PipelineLayout* PipelineLayout = nullptr;
    nri::Pipeline* Pipeline = nullptr;

    NRIPipeline(nri::CoreInterface& core, nri::Device* device,
        nri::Format colorFormat, nri::Format depthFormat)
        : ICore(core), Device(device),
        ColorFormat(colorFormat), DepthFormat(depthFormat)
    {
    }

    ~NRIPipeline() override { Deinit(); }

    bool Init(SharedPtr<NRIShader> vertexShader, SharedPtr<NRIShader> fragmentShader,
        const std::vector<nri::DescriptorSetDesc>& descriptorSets = {},
        const NRIPipelineOptions& options = {})
    {
        Deinit();

        // Pipeline layout
        nri::PipelineLayoutDesc layoutDesc = {};
        layoutDesc.rootRegisterSpace = options.RootRegisterSpace;
        layoutDesc.rootConstants = options.RootConstants.empty() ? nullptr : options.RootConstants.data();
        layoutDesc.rootConstantNum = (uint32_t)options.RootConstants.size();
        layoutDesc.descriptorSets = descriptorSets.empty() ? nullptr : descriptorSets.data();
        layoutDesc.descriptorSetNum = (uint32_t)descriptorSets.size();
        layoutDesc.shaderStages = fragmentShader ? nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER : nri::StageBits::VERTEX_SHADER;

        if (ICore.CreatePipelineLayout(*Device, layoutDesc, PipelineLayout) != nri::Result::SUCCESS)
        {
            Logs::Error("NRIPipeline: failed to create pipeline layout");
            return false;
        }

        // Vertex input
        uint32_t attrCount = 0;
        const nri::VertexAttributeDesc* attrs = NRIVertex::GetAttributes(attrCount);

        nri::VertexStreamDesc streamDesc = NRIVertex::GetStreamDesc(0);

        nri::VertexInputDesc vertexInput = {};
        vertexInput.attributes = attrs;
        vertexInput.attributeNum = (uint8_t)attrCount;
        vertexInput.streams = &streamDesc;
        vertexInput.streamNum = 1;

        // Input assembly
        nri::InputAssemblyDesc inputAssembly = {};
        inputAssembly.topology = nri::Topology::TRIANGLE_LIST;

        // Rasterization
        nri::RasterizationDesc rasterization = {};
        rasterization.fillMode = nri::FillMode::SOLID;
        rasterization.cullMode = options.CullMode;
        rasterization.frontCounterClockwise = true;
        rasterization.depthBias = options.DepthBias;

        // Multisample
        nri::MultisampleDesc multisample = {};
        const uint8_t sampleNum = options.SampleNum ? options.SampleNum : (uint8_t)GUserSettings->MSAACount;
        multisample.sampleNum = sampleNum;
        multisample.sampleMask = nri::ALL;

        // Blend (opaco por padrão, igual ao WebGPU original)
        nri::BlendDesc colorBlend = {};
        colorBlend.srcFactor = options.bAlphaBlend ? nri::BlendFactor::SRC_ALPHA : nri::BlendFactor::ONE;
        colorBlend.dstFactor = options.bAlphaBlend ? nri::BlendFactor::ONE_MINUS_SRC_ALPHA : nri::BlendFactor::ZERO;
        colorBlend.op = nri::BlendOp::ADD;

        nri::BlendDesc alphaBlend = {};
        alphaBlend.srcFactor = nri::BlendFactor::ONE;
        alphaBlend.dstFactor = options.bAlphaBlend ? nri::BlendFactor::ONE_MINUS_SRC_ALPHA : nri::BlendFactor::ZERO;
        alphaBlend.op = nri::BlendOp::ADD;

        nri::ColorAttachmentDesc colorAttachment = {};
        colorAttachment.format = ColorFormat;
        colorAttachment.colorBlend = colorBlend;
        colorAttachment.alphaBlend = alphaBlend;
        colorAttachment.colorWriteMask = nri::ColorWriteBits::RGBA;
        colorAttachment.blendEnabled = options.bAlphaBlend;

        // Depth stencil
        nri::DepthAttachmentDesc depthAttachment = {};
        depthAttachment.compareOp = nri::CompareOp::LESS;
        depthAttachment.write = !options.bAlphaBlend;

        nri::OutputMergerDesc outputMerger = {};
        outputMerger.colors = options.bDepthOnly ? nullptr : &colorAttachment;
        outputMerger.colorNum = options.bDepthOnly ? 0 : 1;
        outputMerger.depth = depthAttachment;
        outputMerger.depthStencilFormat = DepthFormat;

        // Shaders
        nri::ShaderDesc shaders[2] = { vertexShader->ShaderDesc, {} };
        uint32_t shaderNum = 1;
        if (fragmentShader) shaders[shaderNum++] = fragmentShader->ShaderDesc;

        // Pipeline
        nri::GraphicsPipelineDesc pipelineDesc = {};
        pipelineDesc.pipelineLayout = PipelineLayout;
        pipelineDesc.vertexInput = &vertexInput;
        pipelineDesc.inputAssembly = inputAssembly;
        pipelineDesc.rasterization = rasterization;
        pipelineDesc.multisample = sampleNum > 1 ? &multisample : nullptr;
        pipelineDesc.outputMerger = outputMerger;
        pipelineDesc.shaders = shaders;
        pipelineDesc.shaderNum = shaderNum;

        if (ICore.CreateGraphicsPipeline(*Device, pipelineDesc, Pipeline) != nri::Result::SUCCESS)
        {
            Logs::Error("NRIPipeline: failed to create graphics pipeline");
            return false;
        }

        return true;
    }

    void Deinit()
    {
        if (Pipeline) { ICore.DestroyPipeline(Pipeline);       Pipeline = nullptr; }
        if (PipelineLayout) { ICore.DestroyPipelineLayout(PipelineLayout); PipelineLayout = nullptr; }
    }
};