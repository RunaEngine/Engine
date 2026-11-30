// Texture pipeline tests: PNG -> KTX2 (encoder, tool side) -> BC7 / RGBA8 (decoder, runtime side).
// Usage: RunaTextureTests <output dir>

#include "Editor/Import/TextureCompressor.hpp"
#include "Runtime/Asset/GltfSerializer.hpp"
#include "Runtime/Asset/Ktx2Decoder.hpp"
#include <stb_image_write.h>
#include <cmath>
#include <cstdio>
#include <filesystem>

static int GFailures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++GFailures;                                                         \
        }                                                                        \
    } while (0)

static constexpr uint32_t SIZE = 64;

// Smooth gradients plus a checker: easy to compress well, but wrong channels or offsets show up.
static std::vector<uint8_t> MakeImage()
{
    std::vector<uint8_t> rgba(SIZE * SIZE * 4);
    for (uint32_t y = 0; y < SIZE; ++y)
    {
        for (uint32_t x = 0; x < SIZE; ++x)
        {
            uint8_t* p = &rgba[(y * SIZE + x) * 4];
            p[0] = (uint8_t)(x * 4);
            p[1] = (uint8_t)(y * 4);
            p[2] = ((x / 16 + y / 16) % 2) ? 220 : 40;
            p[3] = 255;
        }
    }
    return rgba;
}

static double Psnr(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
{
    double mse = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (i % 4 == 3) continue; // opaque alpha
        double d = (double)a[i] - (double)b[i];
        mse += d * d;
    }
    mse /= (double)(a.size() / 4 * 3);
    return mse == 0.0 ? 100.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

static void TestRoundTrip(bool uastc, double minPsnr)
{
    const std::vector<uint8_t> image = MakeImage();
    TextureCompressionSettings settings;
    settings.bUastc = uastc;

    std::vector<uint8_t> ktx2;
    std::string error;
    CHECK(TextureCompressor::CompressRgba(image.data(), SIZE, SIZE, true, true, settings, ktx2, error));
    CHECK(Ktx2Decoder::IsKtx2(ktx2.data(), ktx2.size()));

    DecodedTexture rgba;
    CHECK(Ktx2Decoder::Decode(ktx2.data(), ktx2.size(), false, rgba, error));
    CHECK(rgba.Format == ETexturePixelFormat::RGBA8 && rgba.Width == SIZE && rgba.Height == SIZE);
    CHECK(rgba.Mips.size() == 7); // 64 -> 1
    CHECK(rgba.bSrgb);
    if (!rgba.Mips.empty())
    {
        const double psnr = Psnr(image, rgba.Mips[0].Data);
        std::printf("  %s: %zu bytes, PSNR %.1f dB\n", uastc ? "UASTC" : "ETC1S", ktx2.size(), psnr);
        CHECK(psnr > minPsnr);
        CHECK(rgba.Mips.back().Width == 1 && rgba.Mips.back().Height == 1);
    }

    DecodedTexture bc7;
    CHECK(Ktx2Decoder::Decode(ktx2.data(), ktx2.size(), true, bc7, error));
    CHECK(bc7.Format == ETexturePixelFormat::BC7 && bc7.Mips.size() == 7);
    if (bc7.Mips.size() == 7)
    {
        CHECK(bc7.Mips[0].RowPitch == SIZE / 4 * 16 && bc7.Mips[0].Data.size() == SIZE / 4 * SIZE / 4 * 16);
        // Mips smaller than a block still occupy one 4x4 block.
        CHECK(bc7.Mips[6].Width == 1 && bc7.Mips[6].Data.size() == 16);
    }
}

static void TestDocument(const std::filesystem::path& outDir)
{
    // A material with an embedded PNG base color and the same PNG as normal map (linear),
    // so one image becomes two KTX2 images (sRGB and linear).
    const std::vector<uint8_t> image = MakeImage();
    std::vector<uint8_t> png;
    stbi_write_png_to_func([](void* ctx, void* data, int size)
    {
        auto* out = (std::vector<uint8_t>*)ctx;
        out->insert(out->end(), (uint8_t*)data, (uint8_t*)data + size);
    }, &png, SIZE, SIZE, 4, image.data(), SIZE * 4);

    AssetDocument doc;
    doc.Images.push_back({ "Checker", "", "image/png", png, {} });
    doc.Textures.push_back({ "Color", 0, -1, {} });
    doc.Textures.push_back({ "Normal", 0, -1, {} });
    MaterialData material;
    material.BaseColorTexture.TextureIndex = 0;
    material.NormalTexture.TextureIndex = 1;
    doc.Materials.push_back(material);

    TextureCompressionStats stats;
    std::string error;
    CHECK(TextureCompressor::CompressDocument(doc, {}, stats, error));
    CHECK(stats.TexturesCompressed == 2);
    CHECK(doc.Images.size() == 2); // the PNG is gone, two KTX2 remain
    for (const TextureData& texture : doc.Textures)
        CHECK(texture.ImageIndex == -1 && texture.BasisuImageIndex >= 0);
    for (const ImageData& img : doc.Images)
        CHECK(img.MimeType == "image/ktx2" && Ktx2Decoder::IsKtx2(img.Data.data(), img.Data.size()));

    std::filesystem::path saved = GltfSerializer::Save(outDir / "Compressed.glb", doc);
    AssetDocument reloaded;
    CHECK(GltfSerializer::Load(saved, reloaded));
    CHECK(reloaded.Textures.size() == 2 && reloaded.Images.size() == 2);
    if (reloaded.Images.size() == 2)
    {
        DecodedTexture color, normal;
        const ImageData& colorImage = reloaded.Images[reloaded.Textures[0].BasisuImageIndex];
        const ImageData& normalImage = reloaded.Images[reloaded.Textures[1].BasisuImageIndex];
        CHECK(Ktx2Decoder::Decode(colorImage.Data.data(), colorImage.Data.size(), true, color, error) && color.bSrgb);
        CHECK(Ktx2Decoder::Decode(normalImage.Data.data(), normalImage.Data.size(), true, normal, error) && !normal.bSrgb);
    }

    // Fallback kept: the PNG stays as "source".
    AssetDocument withFallback;
    withFallback.Images.push_back({ "Checker", "", "image/png", png, {} });
    withFallback.Textures.push_back({ "Color", 0, -1, {} });
    TextureCompressionSettings keep;
    keep.bKeepFallback = true;
    CHECK(TextureCompressor::CompressDocument(withFallback, keep, stats, error));
    CHECK(withFallback.Images.size() == 2 && withFallback.Textures[0].ImageIndex == 0 && withFallback.Textures[0].BasisuImageIndex == 1);
}

static void TestInvalid()
{
    const uint8_t garbage[16] = { 1, 2, 3 };
    DecodedTexture out;
    std::string error;
    CHECK(!Ktx2Decoder::Decode(garbage, sizeof(garbage), true, out, error) && !error.empty());
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <output dir>\n", argv[0]);
        return 2;
    }
    const std::filesystem::path outDir = argv[1];
    std::error_code ec;
    std::filesystem::remove_all(outDir, ec);
    std::filesystem::create_directories(outDir, ec);

    // Thresholds catch broken pipelines (swapped channels, misaligned blocks give < 15 dB), not codec tuning:
    // on this hard-edged test image UASTC lands near 40 dB and ETC1S (default quality) near 27 dB.
    TestRoundTrip(true, 35.0);
    TestRoundTrip(false, 24.0);
    TestDocument(outDir);
    TestInvalid();

    if (GFailures == 0) std::printf("TextureTests: all passed\n");
    else std::fprintf(stderr, "TextureTests: %d failure(s)\n", GFailures);
    return GFailures == 0 ? 0 : 1;
}
