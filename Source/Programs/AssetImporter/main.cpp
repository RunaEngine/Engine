// RunaImport: converts a source glTF into an engine-ready glTF with KTX2 (Basis Universal) textures.
//
//   RunaImport <input.gltf|.glb> <output.gltf|.glb> [options]
//     --etc1s           smaller ETC1S textures instead of UASTC
//     --quality <0-100> encoder quality (UASTC: 100 = no RDO)
//     --effort <0-10>   encoder effort (higher = slower, better)
//     --keep-fallback   keep the PNG/JPEG next to the KTX2 (KHR_texture_basisu becomes optional)
//
// The output format follows the output extension. Used by the build to cook Contents/SourceAssets.

#include "Editor/Import/TextureCompressor.hpp"
#include "Runtime/Asset/GltfSerializer.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>

static int Usage(const char* exe)
{
    std::fprintf(stderr,
        "usage: %s <input.gltf|.glb> <output.gltf|.glb> [--etc1s] [--quality 0-100] [--effort 0-10] [--keep-fallback]\n", exe);
    return 2;
}

int main(int argc, char** argv)
{
    if (argc < 3) return Usage(argv[0]);

    const std::filesystem::path input = argv[1];
    const std::filesystem::path output = argv[2];
    TextureCompressionSettings settings;

    for (int i = 3; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--etc1s") settings.bUastc = false;
        else if (arg == "--keep-fallback") settings.bKeepFallback = true;
        else if (arg == "--quality" && i + 1 < argc) settings.Quality = std::atoi(argv[++i]);
        else if (arg == "--effort" && i + 1 < argc) settings.Effort = std::atoi(argv[++i]);
        else return Usage(argv[0]);
    }

    AssetDocument doc;
    if (!GltfSerializer::Load(input, doc))
        return 1;

    TextureCompressionStats stats;
    std::string error;
    if (!TextureCompressor::CompressDocument(doc, settings, stats, error))
    {
        Logs::Error("RunaImport: %s", error.c_str());
        return 1;
    }

    const std::filesystem::path written = GltfSerializer::Save(output, doc);
    if (written.empty())
        return 1;

    std::printf("RunaImport: %s -> %s (%u texture(s), %llu KB -> %llu KB)\n",
        input.string().c_str(), written.string().c_str(), stats.TexturesCompressed,
        (unsigned long long)(stats.BytesBefore / 1024), (unsigned long long)(stats.BytesAfter / 1024));
    return 0;
}
