// Asset module tests: glTF load, save (.gltf and .glb) and round-trip of geometry, hierarchy and extras.
// Usage: RunaAssetTests <path/to/cube.glb> <output dir>

#include "Runtime/Asset/GltfSerializer.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <string>

static int GFailures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++GFailures;                                                         \
        }                                                                        \
    } while (0)

static bool SameTextureRef(const TextureRef& a, const TextureRef& b)
{
    return a.TextureIndex == b.TextureIndex && (!a.IsSet() || (a.TexCoord == b.TexCoord && a.Scale == b.Scale));
}

static bool SameMaterial(const MaterialData& a, const MaterialData& b)
{
    return a.Name == b.Name && a.Shader == b.Shader && a.Params.Dump() == b.Params.Dump() &&
        a.BaseColorFactor == b.BaseColorFactor && SameTextureRef(a.BaseColorTexture, b.BaseColorTexture) &&
        a.MetallicFactor == b.MetallicFactor && a.RoughnessFactor == b.RoughnessFactor &&
        SameTextureRef(a.MetallicRoughnessTexture, b.MetallicRoughnessTexture) &&
        SameTextureRef(a.NormalTexture, b.NormalTexture) && SameTextureRef(a.OcclusionTexture, b.OcclusionTexture) &&
        SameTextureRef(a.EmissiveTexture, b.EmissiveTexture) && a.EmissiveFactor == b.EmissiveFactor &&
        a.AlphaMode == b.AlphaMode && (a.AlphaMode != EAlphaMode::Mask || a.AlphaCutoff == b.AlphaCutoff) &&
        a.DoubleSided == b.DoubleSided && a.Extras.Dump() == b.Extras.Dump();
}

// a: document as built in memory, b: the same document after Save + Load.
static bool SameDocument(const AssetDocument& a, const AssetDocument& b)
{
    // Save stamps the engine metadata into asset extras.
    Json expectedExtras = a.Extras;
    expectedExtras.Set("runa.type", AssetTypeToString(a.Type));
    expectedExtras.Set("runa.version", ASSET_FORMAT_VERSION);

    bool same = a.Type == b.Type && a.Meshes.size() == b.Meshes.size() && a.Nodes.size() == b.Nodes.size() &&
        a.Materials.size() == b.Materials.size() && a.Scenes.size() == b.Scenes.size() &&
        (a.Scenes.empty() ? -1 : std::max(a.DefaultScene, 0)) == b.DefaultScene && expectedExtras.Dump() == b.Extras.Dump();
    if (!same) return false;

    for (size_t m = 0; m < a.Meshes.size(); ++m)
    {
        const MeshData& ma = a.Meshes[m];
        const MeshData& mb = b.Meshes[m];
        if (ma.Name != mb.Name || ma.Indices != mb.Indices || ma.Vertices.size() != mb.Vertices.size() ||
            ma.SubMeshes.size() != mb.SubMeshes.size() || ma.Extras.Dump() != mb.Extras.Dump())
            return false;
        for (size_t v = 0; v < ma.Vertices.size(); ++v)
        {
            const MeshVertex& va = ma.Vertices[v];
            const MeshVertex& vb = mb.Vertices[v];
            if (va.Position != vb.Position || va.Normal != vb.Normal || va.TexCoord != vb.TexCoord) return false;
        }
        for (size_t s = 0; s < ma.SubMeshes.size(); ++s)
        {
            const SubMesh& sa = ma.SubMeshes[s];
            const SubMesh& sb = mb.SubMeshes[s];
            if (sa.IndexOffset != sb.IndexOffset || sa.IndexCount != sb.IndexCount ||
                sa.MaterialIndex != sb.MaterialIndex || sa.Extras.Dump() != sb.Extras.Dump())
                return false;
        }
    }
    for (size_t n = 0; n < a.Nodes.size(); ++n)
    {
        const NodeData& na = a.Nodes[n];
        const NodeData& nb = b.Nodes[n];
        if (na.Name != nb.Name || na.MeshIndex != nb.MeshIndex || na.LightIndex != nb.LightIndex || na.Children != nb.Children ||
            na.Translation != nb.Translation || na.Rotation != nb.Rotation || na.Scale != nb.Scale ||
            na.Extras.Dump() != nb.Extras.Dump())
            return false;
    }
    for (size_t i = 0; i < a.Materials.size(); ++i)
        if (!SameMaterial(a.Materials[i], b.Materials[i]))
            return false;
    for (size_t i = 0; i < a.Textures.size(); ++i)
    {
        const TextureData& ta = a.Textures[i];
        const TextureData& tb = b.Textures[i];
        if (ta.Name != tb.Name || ta.ImageIndex != tb.ImageIndex || ta.SamplerIndex != tb.SamplerIndex ||
            ta.BasisuImageIndex != tb.BasisuImageIndex || ta.Extras.Dump() != tb.Extras.Dump())
            return false;
    }
    for (size_t i = 0; i < a.Samplers.size(); ++i)
    {
        const SamplerData& sa = a.Samplers[i];
        const SamplerData& sb = b.Samplers[i];
        if (sa.Name != sb.Name || sa.MagFilter != sb.MagFilter || sa.MinFilter != sb.MinFilter ||
            sa.WrapS != sb.WrapS || sa.WrapT != sb.WrapT || sa.Extras.Dump() != sb.Extras.Dump())
            return false;
    }
    if (a.Textures.size() != b.Textures.size() || a.Samplers.size() != b.Samplers.size() || a.Images.size() != b.Images.size() ||
        a.Lights.size() != b.Lights.size())
        return false;
    for (size_t i = 0; i < a.Lights.size(); ++i)
    {
        const LightData& la = a.Lights[i];
        const LightData& lb = b.Lights[i];
        const bool spot = la.Type == ELightType::Spot;
        const bool ranged = la.Type != ELightType::Directional;
        if (la.Name != lb.Name || la.Type != lb.Type || la.Color != lb.Color || la.Intensity != lb.Intensity ||
            (ranged && la.Range != lb.Range) || (spot && (la.InnerConeAngle != lb.InnerConeAngle || la.OuterConeAngle != lb.OuterConeAngle)) ||
            la.bCastShadows != lb.bCastShadows || la.Extras.Dump() != lb.Extras.Dump())
            return false;
    }
    for (size_t i = 0; i < a.Images.size(); ++i)
    {
        const ImageData& ia = a.Images[i];
        const ImageData& ib = b.Images[i];
        if (ia.Name != ib.Name || ia.Uri != ib.Uri || ia.Data != ib.Data || ia.Extras.Dump() != ib.Extras.Dump())
            return false;
        if (ia.IsEmbedded() && ia.MimeType != ib.MimeType) return false;
    }
    for (size_t i = 0; i < a.Scenes.size(); ++i)
        if (a.Scenes[i].Name != b.Scenes[i].Name || a.Scenes[i].RootNodes != b.Scenes[i].RootNodes ||
            a.Scenes[i].Extras.Dump() != b.Scenes[i].Extras.Dump())
            return false;
    return true;
}

static void TestJson()
{
    Json json;
    CHECK(json.IsEmpty());
    json.Set("runa.type", "Model");
    json.Set("runa.version", 1);
    json.Set("user.scale", 2.5);
    json.Set("user.visible", true);
    CHECK(json.Get<std::string>("runa.type").value_or("") == "Model");
    CHECK(json.Get<int>("runa.version").value_or(0) == 1);
    CHECK(json.Get<double>("user.scale").value_or(0.0) == 2.5);
    CHECK(json.Get<bool>("user.visible").value_or(false));
    CHECK(!json.Get<int>("runa.type").has_value());
    CHECK(json.Remove("user.visible") && !json.Has("user.visible"));

    std::optional<Json> parsed = Json::Parse(json.Dump());
    CHECK(parsed && parsed->Dump() == json.Dump());
    CHECK(!Json::Parse("[1, 2]").has_value());
    CHECK(!Json::Parse("{not json").has_value());

    Json copy = json;
    copy.Set("runa.type", "Scene");
    CHECK(json.Get<std::string>("runa.type").value_or("") == "Model");
}

static void TestCube(const std::filesystem::path& cubePath, const std::filesystem::path& outDir)
{
    AssetDocument cube;
    CHECK(GltfSerializer::Load(cubePath, cube));
    CHECK(cube.Type == EAssetType::Model);
    CHECK(cube.Meshes.size() == 1);
    CHECK(cube.Nodes.size() == 1 && cube.Nodes[0].Name == "Cube" && cube.Nodes[0].MeshIndex == 0);
    if (cube.Meshes.size() != 1) return;
    CHECK(cube.Meshes[0].Vertices.size() == 24);
    CHECK(cube.Meshes[0].Indices.size() == 36);
    CHECK(cube.Meshes[0].SubMeshes.size() == 1);
    CHECK(cube.GetDefaultScene() && cube.GetDefaultScene()->RootNodes.size() == 1);

    // Engine and user data through extras
    cube.Extras.Set("author", "tests");
    cube.Nodes[0].Extras.Set("runa.components.Rotator.speed", 45.0);
    cube.Nodes[0].Translation = glm::vec3(1.0f, 2.0f, 3.0f);
    cube.Nodes[0].Rotation = glm::normalize(glm::quat(0.9f, 0.1f, 0.3f, 0.0f));
    cube.Nodes[0].Scale = glm::vec3(2.0f);
    cube.Materials.push_back({});
    cube.Materials[0].Name = "Checker";
    cube.Materials[0].Shader = "Shaders/Custom.slang";
    cube.Materials[0].Params.Set("tint", 0.5);
    cube.Materials[0].Extras.Set("runa.editorColor", "red");
    cube.Materials[0].Extras.Set("blender", 1);
    cube.Meshes[0].SubMeshes[0].MaterialIndex = 0;

    for (EGltfFormat format : { EGltfFormat::Text, EGltfFormat::Binary })
    {
        std::filesystem::path saved = GltfSerializer::Save(outDir / "Cube", cube, format);
        CHECK(!saved.empty());
        CHECK(saved.extension() == (format == EGltfFormat::Binary ? ".glb" : ".gltf"));

        AssetDocument reloaded;
        CHECK(GltfSerializer::Load(saved, reloaded));
        CHECK(SameDocument(cube, reloaded));
        CHECK(reloaded.Extras.Get<std::string>("runa.type").value_or("") == "Model");
        CHECK(reloaded.Extras.Get<int>("runa.version").value_or(0) == ASSET_FORMAT_VERSION);
        CHECK(reloaded.Extras.Get<std::string>("author").value_or("") == "tests");
    }
}

static void TestHierarchyAndSubMeshes(const std::filesystem::path& outDir)
{
    // Quad split in two submeshes sharing vertices, child node, Map type.
    AssetDocument doc;
    doc.Type = EAssetType::Map;
    MeshData mesh;
    mesh.Name = "Quad";
    mesh.Vertices = {
        { { 0, 0, 0 }, { 0, 1, 0 }, { 0, 0 } },
        { { 1, 0, 0 }, { 0, 1, 0 }, { 1, 0 } },
        { { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1 } },
        { { 1, 0, 1 }, { 0, 1, 0 }, { 1, 1 } },
    };
    mesh.Indices = { 0, 2, 1, 1, 2, 3 };
    mesh.SubMeshes.push_back({ 0, 3, 0, {} });
    mesh.SubMeshes.push_back({ 3, 3, 1, {} });
    mesh.SubMeshes[1].Extras.Set("runa.castShadows", false);
    doc.Meshes.push_back(mesh);
    doc.Materials.resize(2);
    doc.Materials[0].Name = "A";
    doc.Materials[1].Name = "B";

    NodeData parent;
    parent.Name = "Parent";
    parent.Translation = glm::vec3(0, 1, 0);
    parent.Children = { 1 };
    NodeData child;
    child.Name = "Child";
    child.MeshIndex = 0;
    child.Translation = glm::vec3(2, 0, 0);
    doc.Nodes = { parent, child };
    doc.Scenes.push_back({ "Level", { 0 }, {} });
    doc.DefaultScene = 0;

    for (EGltfFormat format : { EGltfFormat::Text, EGltfFormat::Binary })
    {
        std::filesystem::path saved = GltfSerializer::Save(outDir / "Level", doc, format);
        AssetDocument reloaded;
        CHECK(GltfSerializer::Load(saved, reloaded));
        CHECK(reloaded.Type == EAssetType::Map);
        CHECK(SameDocument(doc, reloaded)); // also proves shared vertices are not duplicated

        int visited = 0;
        reloaded.ForEachNode(*reloaded.GetDefaultScene(), [&](const NodeData& node, const glm::mat4& world)
        {
            ++visited;
            if (node.Name == "Child") CHECK(glm::vec3(world[3]) == glm::vec3(2, 1, 0));
        });
        CHECK(visited == 2);
    }
}

static void TestMaterials(const std::filesystem::path& outDir)
{
    // Source folder with an external image, as an artist would have it.
    const std::filesystem::path srcDir = outDir / "MaterialSource";
    std::filesystem::create_directories(srcDir / "Textures");
    const std::vector<uint8_t> externalBytes = { 0x89, 'P', 'N', 'G', 1, 2, 3, 4, 5 };
    {
        std::ofstream f(srcDir / "Textures/Checker Board.png", std::ios::binary);
        f.write((const char*)externalBytes.data(), (std::streamsize)externalBytes.size());
    }

    AssetDocument doc;
    doc.SourceDirectory = srcDir;
    doc.Images.push_back({ "External", "Textures/Checker Board.png", "", {}, {} });
    doc.Images.push_back({ "Embedded", "", "image/png", { 0x89, 'P', 'N', 'G', 9, 9 }, {} });
    doc.Samplers.push_back({ "Pixel", SamplerData::NEAREST, SamplerData::NEAREST_MIPMAP_LINEAR, SamplerData::CLAMP_TO_EDGE, SamplerData::MIRRORED_REPEAT, {} });
    doc.Textures.push_back({ "Albedo", 0, 0, {} });
    doc.Textures.push_back({ "Normal", 1, -1, {} });

    MaterialData mat;
    mat.Name = "Brick";
    mat.BaseColorFactor = glm::vec4(0.8f, 0.5f, 0.25f, 1.0f);
    mat.BaseColorTexture = { 0, 0, 1.0f };
    mat.MetallicFactor = 0.0f;
    mat.RoughnessFactor = 0.75f;
    mat.MetallicRoughnessTexture = { 1, 0, 1.0f };
    mat.NormalTexture = { 1, 0, 0.5f };
    mat.OcclusionTexture = { 0, 0, 0.25f };
    mat.EmissiveTexture = { 0, 0, 1.0f };
    mat.EmissiveFactor = glm::vec3(1.0f, 0.5f, 0.0f);
    mat.AlphaMode = EAlphaMode::Mask;
    mat.AlphaCutoff = 0.25f;
    mat.DoubleSided = true;
    doc.Materials.push_back(mat);
    MaterialData glass;
    glass.Name = "Glass";
    glass.AlphaMode = EAlphaMode::Blend;
    doc.Materials.push_back(glass);

    // .gltf in another folder: the external image is copied, keeping its relative path.
    const std::filesystem::path gltfDir = outDir / "MaterialText";
    std::filesystem::path savedText = GltfSerializer::Save(gltfDir / "Brick.gltf", doc);
    CHECK(!savedText.empty());
    CHECK(std::filesystem::exists(gltfDir / "Textures/Checker Board.png"));
    AssetDocument text;
    CHECK(GltfSerializer::Load(savedText, text));
    CHECK(SameDocument(doc, text));

    // .glb: external images are embedded, so the file is self-contained.
    std::filesystem::path savedBinary = GltfSerializer::Save(outDir / "MaterialBinary" / "Brick.glb", doc);
    AssetDocument binary;
    CHECK(GltfSerializer::Load(savedBinary, binary));
    CHECK(binary.Images.size() == 2);
    if (binary.Images.size() == 2)
    {
        CHECK(binary.Images[0].IsEmbedded());
        CHECK(binary.Images[0].Data == externalBytes);
        CHECK(binary.Images[0].MimeType == "image/png");
        CHECK(binary.Images[1].Data == doc.Images[1].Data);
    }
    CHECK(binary.Materials.size() == 2 && SameMaterial(binary.Materials[0], mat));

    // Missing external image cannot be embedded.
    AssetDocument broken;
    broken.SourceDirectory = srcDir;
    broken.Images.push_back({ "Missing", "Textures/Nope.png", "", {}, {} });
    CHECK(GltfSerializer::Save(outDir / "Broken.glb", broken).empty());
}

static void TestHandWrittenGltf(const std::filesystem::path& outDir)
{
    // Data URI image ("hello" in base64) and default material values from the spec.
    const std::filesystem::path path = outDir / "HandWritten.gltf";
    {
        std::ofstream f(path);
        f << R"({"asset":{"version":"2.0"},
            "images":[{"uri":"data:image/png;base64,aGVsbG8="}],
            "textures":[{"source":0}],
            "materials":[{"name":"M","pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}]})";
    }
    AssetDocument doc;
    CHECK(GltfSerializer::Load(path, doc));
    CHECK(doc.Images.size() == 1 && doc.Images[0].IsEmbedded() && doc.Images[0].MimeType == "image/png");
    if (doc.Images.size() == 1)
        CHECK(std::string(doc.Images[0].Data.begin(), doc.Images[0].Data.end()) == "hello");
    CHECK(doc.Materials.size() == 1);
    if (doc.Materials.size() == 1)
    {
        const MaterialData& m = doc.Materials[0];
        CHECK(m.Shader == DEFAULT_MATERIAL_SHADER);
        CHECK(m.MetallicFactor == 1.0f && m.RoughnessFactor == 1.0f && m.BaseColorFactor == glm::vec4(1.0f));
        CHECK(m.BaseColorTexture.TextureIndex == 0 && m.AlphaMode == EAlphaMode::Opaque && !m.DoubleSided);
    }

    // Required extensions the engine does not implement must fail to load.
    const std::filesystem::path required = outDir / "RequiredExt.gltf";
    {
        std::ofstream f(required);
        f << R"({"asset":{"version":"2.0"},"extensionsUsed":["EXT_unknown"],"extensionsRequired":["EXT_unknown"]})";
    }
    AssetDocument unsupported;
    CHECK(!GltfSerializer::Load(required, unsupported));
}

static std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream f(path);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

static void TestBasisuExtension(const std::filesystem::path& outDir)
{
    // Texture 0: KTX2 with PNG fallback (extension used, not required).
    // The bytes are opaque to the serializer; real KTX2 data is covered by the texture compression test.
    AssetDocument doc;
    doc.Images.push_back({ "png", "", "image/png", { 1, 2, 3 }, {} });
    doc.Images.push_back({ "ktx", "", "image/ktx2", { 0xAB, 'K', 'T', 'X', ' ', '2', '0' }, {} });
    TextureData withFallback;
    withFallback.ImageIndex = 0;
    withFallback.BasisuImageIndex = 1;
    doc.Textures.push_back(withFallback);

    std::filesystem::path optional = GltfSerializer::Save(outDir / "BasisuOptional.gltf", doc);
    std::string json = ReadText(optional);
    CHECK(json.find("\"extensionsUsed\"") != std::string::npos);
    CHECK(json.find("\"extensionsRequired\"") == std::string::npos);
    AssetDocument reloaded;
    CHECK(GltfSerializer::Load(optional, reloaded));
    CHECK(SameDocument(doc, reloaded));

    // Texture 1: KTX2 only, so the extension becomes required.
    TextureData ktxOnly;
    ktxOnly.BasisuImageIndex = 1;
    doc.Textures.push_back(ktxOnly);
    std::filesystem::path required = GltfSerializer::Save(outDir / "BasisuRequired.glb", doc);
    AssetDocument reloadedRequired;
    CHECK(GltfSerializer::Load(required, reloadedRequired));
    CHECK(SameDocument(doc, reloadedRequired));
    std::filesystem::path requiredText = GltfSerializer::Save(outDir / "BasisuRequired.gltf", doc);
    CHECK(ReadText(requiredText).find("\"extensionsRequired\"") != std::string::npos);
}

static void TestLights(const std::filesystem::path& outDir)
{
    AssetDocument doc;
    doc.Type = EAssetType::Map;
    LightData sun;
    sun.Name = "Sun";
    sun.Type = ELightType::Directional;
    sun.Color = glm::vec3(1.0f, 0.95f, 0.8f);
    sun.Intensity = 3.0f;
    LightData lamp;
    lamp.Name = "Lamp";
    lamp.Type = ELightType::Point;
    lamp.Intensity = 40.0f;
    lamp.Range = 12.0f;
    lamp.bCastShadows = false;
    lamp.Extras.Set("flicker", true);
    LightData spot;
    spot.Name = "Spot";
    spot.Type = ELightType::Spot;
    spot.InnerConeAngle = 0.25f;
    spot.OuterConeAngle = 0.5f;
    doc.Lights = { sun, lamp, spot };

    for (int i = 0; i < 3; ++i)
    {
        NodeData node;
        node.Name = "LightNode" + std::to_string(i);
        node.LightIndex = i;
        node.Translation = glm::vec3((float)i, 2.0f, 0.0f);
        doc.Nodes.push_back(node);
    }
    doc.Scenes.push_back({ "Lights", { 0, 1, 2 }, {} });
    doc.DefaultScene = 0;

    for (EGltfFormat format : { EGltfFormat::Text, EGltfFormat::Binary })
    {
        std::filesystem::path saved = GltfSerializer::Save(outDir / "Lights", doc, format);
        AssetDocument reloaded;
        CHECK(GltfSerializer::Load(saved, reloaded));
        CHECK(SameDocument(doc, reloaded));
        if (reloaded.Lights.size() == 3)
            CHECK(!reloaded.Lights[1].bCastShadows && reloaded.Lights[1].Extras.Get<bool>("flicker", false));
    }
}

static void TestLargeMesh(const std::filesystem::path& outDir)
{
    // More than 65535 vertices: forces 32-bit indices.
    AssetDocument doc;
    MeshData mesh;
    const uint32_t count = 70000;
    mesh.Vertices.resize(count);
    for (uint32_t i = 0; i < count; ++i) mesh.Vertices[i].Position = glm::vec3((float)i, 0, 0);
    for (uint32_t i = 0; i + 2 < count; i += 3) mesh.Indices.insert(mesh.Indices.end(), { i, i + 1, i + 2 });
    mesh.SubMeshes.push_back({ 0, (uint32_t)mesh.Indices.size(), -1, {} });
    doc.Meshes.push_back(std::move(mesh));
    NodeData big;
    big.Name = "Big";
    big.MeshIndex = 0;
    doc.Nodes.push_back(big);
    doc.Scenes.push_back({ "", { 0 }, {} });

    std::filesystem::path saved = GltfSerializer::Save(outDir / "Big.glb", doc);
    AssetDocument reloaded;
    CHECK(GltfSerializer::Load(saved, reloaded));
    CHECK(SameDocument(doc, reloaded));
}

static void TestInvalid(const std::filesystem::path& outDir)
{
    AssetDocument doc;
    MeshData mesh;
    mesh.Vertices.resize(3);
    mesh.Indices = { 0, 1, 5 }; // out of range
    mesh.SubMeshes.push_back({ 0, 3, -1, {} });
    doc.Meshes.push_back(std::move(mesh));
    CHECK(GltfSerializer::Save(outDir / "Invalid.gltf", doc).empty());

    AssetDocument missing;
    CHECK(!GltfSerializer::Load(outDir / "DoesNotExist.glb", missing));
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <cube.glb> <output dir>\n", argv[0]);
        return 2;
    }
    const std::filesystem::path cubePath = argv[1];
    const std::filesystem::path outDir = argv[2];
    std::error_code ec;
    std::filesystem::remove_all(outDir, ec);
    std::filesystem::create_directories(outDir, ec);

    TestJson();
    TestCube(cubePath, outDir);
    TestHierarchyAndSubMeshes(outDir);
    TestMaterials(outDir);
    TestHandWrittenGltf(outDir);
    TestBasisuExtension(outDir);
    TestLights(outDir);
    TestLargeMesh(outDir);
    TestInvalid(outDir);

    if (GFailures == 0) std::printf("AssetTests: all passed\n");
    else std::fprintf(stderr, "AssetTests: %d failure(s)\n", GFailures);
    return GFailures == 0 ? 0 : 1;
}
