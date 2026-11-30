#pragma once

// Converts the PNG/JPEG textures of an AssetDocument to KTX2 (Basis Universal), referenced through
// the glTF extension KHR_texture_basisu. Editor/tool side only: links basisu_encoder, which must
// never be linked into the runtime.

#include "Runtime/Asset/AssetDocument.hpp"
#include "Runtime/Utils/Logs.hpp"
#include <encoder/basisu_comp.h>
#include <encoder/basisu_enc.h>
#include <stb_image.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

struct TextureCompressionSettings
{
    // UASTC: high quality (BC7-like), larger. ETC1S: much smaller, lower quality.
    bool bUastc = true;
    // 0-100. UASTC: 100 = no RDO (best quality); lower values trade quality for smaller files. -1 = encoder default.
    int Quality = -1;
    // 0-10, higher = slower and better. -1 = encoder default.
    int Effort = -1;
    // Keep the original PNG/JPEG as the glTF "source" fallback (the extension becomes optional).
    bool bKeepFallback = false;
};

struct TextureCompressionStats
{
    uint32_t TexturesCompressed = 0;
    uint64_t BytesBefore = 0;
    uint64_t BytesAfter = 0;
};

class TextureCompressor
{
public:
    static void InitEncoder()
    {
        static std::once_flag flag;
        std::call_once(flag, [] { basisu::basisu_encoder_init(); });
    }

    // rgba: tightly packed RGBA8. srgb: color data (base color, emissive); false for linear data (normals, ORM).
    // wrap: mipmaps are filtered with wrap addressing instead of clamp.
    static bool CompressRgba(const uint8_t* rgba, uint32_t width, uint32_t height, bool srgb, bool wrap,
        const TextureCompressionSettings& settings, std::vector<uint8_t>& outKtx2, std::string& error)
    {
        InitEncoder();

        uint32_t flags = basisu::cFlagKTX2 | basisu::cFlagKTX2UASTCSuperCompression | basisu::cFlagThreaded |
            (wrap ? basisu::cFlagGenMipsWrap : basisu::cFlagGenMipsClamp);
        if (srgb) flags |= basisu::cFlagSRGB;

        const basist::basis_tex_format mode = settings.bUastc ? basist::basis_tex_format::cUASTC_LDR_4x4 : basist::basis_tex_format::cETC1S;
        size_t size = 0;
        void* data = basisu::basis_compress2(mode, rgba, width, height, width, flags, settings.Quality, settings.Effort, &size);
        if (!data)
        {
            error = "Basis Universal encoder failed";
            return false;
        }
        outKtx2.assign((const uint8_t*)data, (const uint8_t*)data + size);
        basisu::basis_free_data(data);
        return true;
    }

    // Compresses every texture that has a PNG/JPEG source and no KTX2 image yet.
    static bool CompressDocument(AssetDocument& doc, const TextureCompressionSettings& settings,
        TextureCompressionStats& stats, std::string& error)
    {
        stats = {};
        const std::vector<bool> isColor = FindColorTextures(doc);

        // The same image used with the same color space and wrap mode is compressed once.
        std::map<std::tuple<int32_t, bool, bool>, int32_t> compressedImages;

        for (size_t t = 0; t < doc.Textures.size(); ++t)
        {
            TextureData& texture = doc.Textures[t];
            if (texture.BasisuImageIndex >= 0 || texture.ImageIndex < 0) continue;

            const ImageData& source = doc.Images[texture.ImageIndex];
            if (source.MimeType == "image/ktx2")
            {
                texture.BasisuImageIndex = texture.ImageIndex;
                texture.ImageIndex = -1;
                continue;
            }

            bool wrap = true;
            if (texture.SamplerIndex >= 0)
            {
                const SamplerData& sampler = doc.Samplers[texture.SamplerIndex];
                wrap = sampler.WrapS != SamplerData::CLAMP_TO_EDGE || sampler.WrapT != SamplerData::CLAMP_TO_EDGE;
            }

            auto key = std::make_tuple(texture.ImageIndex, (bool)isColor[t], wrap);
            if (auto it = compressedImages.find(key); it != compressedImages.end())
            {
                texture.BasisuImageIndex = it->second;
                if (!settings.bKeepFallback) texture.ImageIndex = -1;
                continue;
            }

            std::vector<uint8_t> encoded;
            if (!ReadImageBytes(doc, source, encoded, error))
                return false;

            int width = 0, height = 0, channels = 0;
            stbi_uc* pixels = stbi_load_from_memory(encoded.data(), (int)encoded.size(), &width, &height, &channels, STBI_rgb_alpha);
            if (!pixels)
            {
                error = "cannot decode image '" + DescribeImage(source) + "': " + stbi_failure_reason();
                return false;
            }

            ImageData ktx2;
            ktx2.Name = source.Name;
            ktx2.MimeType = "image/ktx2";
            const bool ok = CompressRgba(pixels, (uint32_t)width, (uint32_t)height, isColor[t], wrap, settings, ktx2.Data, error);
            stbi_image_free(pixels);
            if (!ok)
            {
                error = "image '" + DescribeImage(source) + "': " + error;
                return false;
            }

            stats.TexturesCompressed++;
            stats.BytesBefore += encoded.size();
            stats.BytesAfter += ktx2.Data.size();

            doc.Images.push_back(std::move(ktx2));
            texture.BasisuImageIndex = (int32_t)doc.Images.size() - 1;
            compressedImages.emplace(key, texture.BasisuImageIndex);
            if (!settings.bKeepFallback) texture.ImageIndex = -1;
        }

        RemoveUnusedImages(doc);
        return true;
    }

private:
    // Base color and emissive hold sRGB color; everything else is linear data.
    static std::vector<bool> FindColorTextures(const AssetDocument& doc)
    {
        std::vector<bool> isColor(doc.Textures.size(), false);
        for (const MaterialData& material : doc.Materials)
        {
            if (material.BaseColorTexture.IsSet()) isColor[material.BaseColorTexture.TextureIndex] = true;
            if (material.EmissiveTexture.IsSet()) isColor[material.EmissiveTexture.TextureIndex] = true;
        }
        return isColor;
    }

    static std::string DescribeImage(const ImageData& image)
    {
        if (!image.Uri.empty()) return image.Uri;
        return image.Name.empty() ? std::string("<embedded>") : image.Name;
    }

    static bool ReadImageBytes(const AssetDocument& doc, const ImageData& image, std::vector<uint8_t>& out, std::string& error)
    {
        if (image.IsEmbedded())
        {
            out = image.Data;
            return true;
        }
        const std::filesystem::path path = doc.SourceDirectory / image.Uri;
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f)
        {
            error = "cannot read image " + path.string();
            return false;
        }
        out.resize((size_t)f.tellg());
        f.seekg(0);
        f.read((char*)out.data(), (std::streamsize)out.size());
        return true;
    }

    static void RemoveUnusedImages(AssetDocument& doc)
    {
        std::vector<bool> used(doc.Images.size(), false);
        for (const TextureData& texture : doc.Textures)
        {
            if (texture.ImageIndex >= 0) used[texture.ImageIndex] = true;
            if (texture.BasisuImageIndex >= 0) used[texture.BasisuImageIndex] = true;
        }

        std::vector<int32_t> remap(doc.Images.size(), -1);
        std::vector<ImageData> kept;
        for (size_t i = 0; i < doc.Images.size(); ++i)
        {
            if (!used[i]) continue;
            remap[i] = (int32_t)kept.size();
            kept.push_back(std::move(doc.Images[i]));
        }
        doc.Images = std::move(kept);

        for (TextureData& texture : doc.Textures)
        {
            if (texture.ImageIndex >= 0) texture.ImageIndex = remap[texture.ImageIndex];
            if (texture.BasisuImageIndex >= 0) texture.BasisuImageIndex = remap[texture.BasisuImageIndex];
        }
    }
};
