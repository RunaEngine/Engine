#pragma once

// Reads and writes AssetDocument as glTF 2.0.
//   Load: any glTF 2.0 file (.gltf/.glb) through cgltf, triangle primitives only.
//   Save: ".gltf" (JSON + external ".bin") or ".glb" (single binary file), written with yyjson.
// Extras of asset, scenes, nodes, meshes, primitives and materials round-trip unchanged.

#include "Config.hpp"
#include "Runtime/Asset/AssetDocument.hpp"
#include "Runtime/Core/Json/Json.hpp"
#include "Runtime/Utils/Logs.hpp"
#include <cgltf.h>
#include <yyjson.h>
#include <glm/gtc/type_ptr.hpp>
#include <cctype>
#include <cstring>
#include <limits>
#include <optional>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <tuple>
#include <vector>

enum class EGltfFormat : uint8_t
{
    Auto = 0,   // from the file extension: ".glb" -> Binary, otherwise Text
    Text,       // .gltf + .bin
    Binary,     // .glb
};

class GltfSerializer
{
public:
    static bool Load(const std::filesystem::path& path, AssetDocument& outDoc)
    {
        outDoc = AssetDocument();
        const std::string pathStr = path.string();

        cgltf_options options = {};
        cgltf_data* data = nullptr;
        if (cgltf_parse_file(&options, pathStr.c_str(), &data) != cgltf_result_success)
        {
            Logs::Error("glTF: failed to parse %s", pathStr.c_str());
            return false;
        }

        struct DataGuard { cgltf_data* d; ~DataGuard() { cgltf_free(d); } } guard{ data };

        if (cgltf_load_buffers(&options, data, pathStr.c_str()) != cgltf_result_success)
        {
            Logs::Error("glTF: failed to load buffers of %s", pathStr.c_str());
            return false;
        }
        if (cgltf_validate(data) != cgltf_result_success)
        {
            Logs::Error("glTF: invalid file %s", pathStr.c_str());
            return false;
        }

        for (cgltf_size i = 0; i < data->extensions_required_count; ++i)
        {
            if (!IsSupportedExtension(data->extensions_required[i]))
            {
                Logs::Error("glTF: %s requires unsupported extension %s", pathStr.c_str(), data->extensions_required[i]);
                return false;
            }
        }
        for (cgltf_size i = 0; i < data->extensions_used_count; ++i)
        {
            if (!IsSupportedExtension(data->extensions_used[i]))
                Logs::Log("glTF: %s uses extension %s, which is ignored", pathStr.c_str(), data->extensions_used[i]);
        }

        outDoc.SourceDirectory = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
        outDoc.Extras = ReadExtras(data->asset.extras, pathStr);
        std::string typeName = outDoc.Extras.Get<std::string>(std::string(ASSET_EXTRAS_KEY) + ".type", "Model");
        outDoc.Type = AssetTypeFromString(typeName);
        if (outDoc.Type == EAssetType::Unknown)
        {
            Logs::Error("glTF: %s has unknown asset type '%s', loading as Model", pathStr.c_str(), typeName.c_str());
            outDoc.Type = EAssetType::Model;
        }

        outDoc.Samplers.resize(data->samplers_count);
        for (cgltf_size i = 0; i < data->samplers_count; ++i)
        {
            const cgltf_sampler& src = data->samplers[i];
            SamplerData& sampler = outDoc.Samplers[i];
            sampler.Name = src.name ? src.name : "";
            sampler.MagFilter = (int)src.mag_filter;
            sampler.MinFilter = (int)src.min_filter;
            sampler.WrapS = (int)src.wrap_s;
            sampler.WrapT = (int)src.wrap_t;
            sampler.Extras = ReadExtras(src.extras, pathStr);
        }

        outDoc.Images.resize(data->images_count);
        for (cgltf_size i = 0; i < data->images_count; ++i)
        {
            if (!ReadImage(options, data->images[i], outDoc.Images[i], pathStr))
                return false;
        }

        outDoc.Textures.resize(data->textures_count);
        for (cgltf_size i = 0; i < data->textures_count; ++i)
        {
            const cgltf_texture& src = data->textures[i];
            TextureData& texture = outDoc.Textures[i];
            texture.Name = src.name ? src.name : "";
            texture.ImageIndex = src.image ? (int32_t)cgltf_image_index(data, src.image) : -1;
            texture.SamplerIndex = src.sampler ? (int32_t)cgltf_sampler_index(data, src.sampler) : -1;
            if (src.has_basisu && src.basisu_image)
                texture.BasisuImageIndex = (int32_t)cgltf_image_index(data, src.basisu_image);
            texture.Extras = ReadExtras(src.extras, pathStr);
        }

        outDoc.Materials.resize(data->materials_count);
        for (cgltf_size i = 0; i < data->materials_count; ++i)
            ReadMaterial(data, data->materials[i], outDoc.Materials[i], pathStr);

        outDoc.Lights.resize(data->lights_count);
        for (cgltf_size i = 0; i < data->lights_count; ++i)
            ReadLight(data->lights[i], outDoc.Lights[i], pathStr);

        outDoc.Meshes.resize(data->meshes_count);
        for (cgltf_size i = 0; i < data->meshes_count; ++i)
        {
            if (!ReadMesh(data, data->meshes[i], outDoc.Meshes[i], pathStr))
                return false;
        }

        outDoc.Nodes.resize(data->nodes_count);
        for (cgltf_size i = 0; i < data->nodes_count; ++i)
            ReadNode(data, data->nodes[i], outDoc.Nodes[i], pathStr);

        for (cgltf_size i = 0; i < data->scenes_count; ++i)
        {
            const cgltf_scene& src = data->scenes[i];
            SceneData scene;
            scene.Name = src.name ? src.name : "";
            scene.Extras = ReadExtras(src.extras, pathStr);
            for (cgltf_size n = 0; n < src.nodes_count; ++n)
                scene.RootNodes.push_back((uint32_t)cgltf_node_index(data, src.nodes[n]));
            outDoc.Scenes.push_back(std::move(scene));
        }
        outDoc.DefaultScene = data->scene ? (int32_t)cgltf_scene_index(data, data->scene) : -1;

        // A file without scenes still has nodes to show: put every parentless node in one scene.
        if (outDoc.Scenes.empty() && data->nodes_count > 0)
        {
            SceneData scene;
            for (cgltf_size n = 0; n < data->nodes_count; ++n)
                if (!data->nodes[n].parent) scene.RootNodes.push_back((uint32_t)n);
            outDoc.Scenes.push_back(std::move(scene));
            outDoc.DefaultScene = 0;
        }

        std::string error;
        if (!outDoc.Validate(error))
        {
            Logs::Error("glTF: %s: %s", pathStr.c_str(), error.c_str());
            return false;
        }
        return true;
    }

    // Writes the document. Returns the path actually written (the extension follows the format), or empty on failure.
    static std::filesystem::path Save(const std::filesystem::path& path, const AssetDocument& doc, EGltfFormat format = EGltfFormat::Auto)
    {
        std::string error;
        if (!doc.Validate(error))
        {
            Logs::Error("glTF: refusing to save invalid document: %s", error.c_str());
            return {};
        }

        if (format == EGltfFormat::Auto)
            format = (path.extension() == ".glb") ? EGltfFormat::Binary : EGltfFormat::Text;

        std::filesystem::path outPath = path;
        outPath.replace_extension(format == EGltfFormat::Binary ? ".glb" : ".gltf");
        std::filesystem::path binPath = outPath;
        binPath.replace_extension(".bin");

        std::error_code ec;
        if (outPath.has_parent_path())
            std::filesystem::create_directories(outPath.parent_path(), ec);

        Writer writer;
        writer.EmbedExternalImages = format == EGltfFormat::Binary;
        writer.OutputDirectory = outPath.has_parent_path() ? outPath.parent_path() : std::filesystem::path(".");
        std::string json = writer.Build(doc, format == EGltfFormat::Text ? binPath.filename().string() : std::string());
        if (json.empty())
        {
            Logs::Error("glTF: failed to serialize %s%s%s", outPath.string().c_str(),
                writer.Error.empty() ? "" : ": ", writer.Error.c_str());
            return {};
        }

        // External images referenced by a .gltf saved to another folder are copied next to it.
        for (const auto& [from, to] : writer.FileCopies)
        {
            std::filesystem::create_directories(to.parent_path(), ec);
            std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
            {
                Logs::Error("glTF: failed to copy image %s to %s", from.string().c_str(), to.string().c_str());
                return {};
            }
        }

        bool ok = false;
        if (format == EGltfFormat::Binary)
        {
            ok = WriteFileAtomic(outPath, [&](std::ofstream& f) { WriteGlb(f, json, writer.Blob); });
        }
        else
        {
            ok = WriteFileAtomic(outPath, [&](std::ofstream& f) { f.write(json.data(), (std::streamsize)json.size()); });
            if (ok && !writer.Blob.empty())
                ok = WriteFileAtomic(binPath, [&](std::ofstream& f) { f.write((const char*)writer.Blob.data(), (std::streamsize)writer.Blob.size()); });
        }

        if (!ok)
        {
            Logs::Error("glTF: failed to write %s", outPath.string().c_str());
            return {};
        }
        return outPath;
    }

private:
    // ---------------------------------------------------------------- Load

    static Json ReadExtras(const cgltf_extras& extras, const std::string& file)
    {
        if (!extras.data) return {};
        std::optional<Json> json = Json::Parse(extras.data);
        if (!json)
        {
            Logs::Error("glTF: %s: ignoring extras that are not a JSON object", file.c_str());
            return {};
        }
        return std::move(*json);
    }

    static bool IsSupportedExtension(const char* name)
    {
        // Quantized attributes are decoded by cgltf_accessor_read_float.
        return std::strcmp(name, "KHR_mesh_quantization") == 0 || std::strcmp(name, KHR_TEXTURE_BASISU) == 0 ||
            std::strcmp(name, KHR_LIGHTS_PUNCTUAL) == 0;
    }

    static TextureRef ReadTextureRef(const cgltf_data* data, const cgltf_texture_view& view, const std::string& file)
    {
        TextureRef ref;
        if (!view.texture) return ref;
        ref.TextureIndex = (int32_t)cgltf_texture_index(data, view.texture);
        ref.TexCoord = (uint32_t)view.texcoord;
        ref.Scale = view.scale;
        if (view.has_transform)
            Logs::Log("glTF: %s: KHR_texture_transform is not supported and is ignored", file.c_str());
        return ref;
    }

    static void ReadMaterial(const cgltf_data* data, const cgltf_material& src, MaterialData& mat, const std::string& file)
    {
        mat.Name = src.name ? src.name : "";

        if (src.has_pbr_metallic_roughness)
        {
            const cgltf_pbr_metallic_roughness& pbr = src.pbr_metallic_roughness;
            mat.BaseColorFactor = glm::make_vec4(pbr.base_color_factor);
            mat.BaseColorTexture = ReadTextureRef(data, pbr.base_color_texture, file);
            mat.MetallicFactor = pbr.metallic_factor;
            mat.RoughnessFactor = pbr.roughness_factor;
            mat.MetallicRoughnessTexture = ReadTextureRef(data, pbr.metallic_roughness_texture, file);
        }
        mat.NormalTexture = ReadTextureRef(data, src.normal_texture, file);
        mat.OcclusionTexture = ReadTextureRef(data, src.occlusion_texture, file);
        mat.EmissiveTexture = ReadTextureRef(data, src.emissive_texture, file);
        mat.EmissiveFactor = glm::make_vec3(src.emissive_factor);
        mat.AlphaMode = src.alpha_mode == cgltf_alpha_mode_mask ? EAlphaMode::Mask
            : src.alpha_mode == cgltf_alpha_mode_blend ? EAlphaMode::Blend : EAlphaMode::Opaque;
        mat.AlphaCutoff = src.alpha_cutoff;
        mat.DoubleSided = src.double_sided;

        // Lift engine data out of extras.
        mat.Extras = ReadExtras(src.extras, file);
        const std::string key(ASSET_EXTRAS_KEY);
        mat.Shader = mat.Extras.Get<std::string>(key + ".shader", std::string(DEFAULT_MATERIAL_SHADER));
        mat.Params = mat.Extras.GetObject(key + ".params");
        mat.Extras.Remove(key + ".shader");
        mat.Extras.Remove(key + ".params");
        mat.Extras.RemoveIfEmpty(key);
    }

    static void ReadLight(const cgltf_light& src, LightData& light, const std::string& file)
    {
        light.Name = src.name ? src.name : "";
        light.Type = src.type == cgltf_light_type_directional ? ELightType::Directional
            : src.type == cgltf_light_type_spot ? ELightType::Spot : ELightType::Point;
        light.Color = glm::make_vec3(src.color);
        light.Intensity = src.intensity;
        light.Range = src.range;
        light.InnerConeAngle = src.spot_inner_cone_angle;
        light.OuterConeAngle = src.spot_outer_cone_angle;

        light.Extras = ReadExtras(src.extras, file);
        const std::string key = std::string(ASSET_EXTRAS_KEY) + ".castShadows";
        light.bCastShadows = light.Extras.Get<bool>(key, true);
        light.Extras.Remove(key);
        light.Extras.RemoveIfEmpty(ASSET_EXTRAS_KEY);
    }

    static bool ReadImage(const cgltf_options& options, const cgltf_image& src, ImageData& image, const std::string& file)
    {
        image.Name = src.name ? src.name : "";
        image.Extras = ReadExtras(src.extras, file);
        image.MimeType = src.mime_type ? src.mime_type : "";

        if (src.buffer_view)
        {
            const uint8_t* bytes = (const uint8_t*)cgltf_buffer_view_data(src.buffer_view);
            if (!bytes)
            {
                Logs::Error("glTF: %s: image '%s' has no buffer data", file.c_str(), image.Name.c_str());
                return false;
            }
            image.Data.assign(bytes, bytes + src.buffer_view->size);
            return true;
        }
        if (!src.uri)
        {
            Logs::Error("glTF: %s: image '%s' has neither uri nor bufferView", file.c_str(), image.Name.c_str());
            return false;
        }

        std::string_view uri = src.uri;
        if (uri.starts_with("data:"))
        {
            size_t comma = uri.find(";base64,");
            if (comma == std::string_view::npos)
            {
                Logs::Error("glTF: %s: image '%s' has a non-base64 data URI", file.c_str(), image.Name.c_str());
                return false;
            }
            image.MimeType = std::string(uri.substr(5, comma - 5));
            std::string_view base64 = uri.substr(comma + 8);
            size_t padding = base64.ends_with("==") ? 2 : base64.ends_with("=") ? 1 : 0;
            cgltf_size size = base64.size() / 4 * 3 - padding;
            void* decoded = nullptr;
            if (cgltf_load_buffer_base64(&options, size, base64.data(), &decoded) != cgltf_result_success)
            {
                Logs::Error("glTF: %s: failed to decode image '%s'", file.c_str(), image.Name.c_str());
                return false;
            }
            image.Data.assign((uint8_t*)decoded, (uint8_t*)decoded + size);
            std::free(decoded);
            return true;
        }

        std::string decodedUri(uri);
        cgltf_decode_uri(decodedUri.data());
        decodedUri.resize(std::strlen(decodedUri.c_str()));
        image.Uri = decodedUri;
        return true;
    }

    static bool ReadMesh(const cgltf_data* data, const cgltf_mesh& src, MeshData& mesh, const std::string& file)
    {
        mesh.Name = src.name ? src.name : "";
        mesh.Extras = ReadExtras(src.extras, file);

        // Primitives sharing the same attribute accessors (as written by Save) share vertices.
        std::map<std::tuple<const cgltf_accessor*, const cgltf_accessor*, const cgltf_accessor*>, uint32_t> vertexSets;

        for (cgltf_size p = 0; p < src.primitives_count; ++p)
        {
            const cgltf_primitive& prim = src.primitives[p];
            if (prim.has_draco_mesh_compression)
            {
                Logs::Error("glTF: %s: Draco-compressed meshes are not supported", file.c_str());
                return false;
            }
            if (prim.type != cgltf_primitive_type_triangles)
            {
                Logs::Error("glTF: %s: mesh '%s' primitive %u is not triangles, skipped", file.c_str(), mesh.Name.c_str(), (unsigned)p);
                continue;
            }

            const cgltf_accessor* position = nullptr;
            const cgltf_accessor* normal = nullptr;
            const cgltf_accessor* uv = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
            {
                const cgltf_attribute& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position) position = attr.data;
                else if (attr.type == cgltf_attribute_type_normal) normal = attr.data;
                else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) uv = attr.data;
            }
            if (!position)
            {
                Logs::Error("glTF: %s: mesh '%s' primitive %u has no POSITION, skipped", file.c_str(), mesh.Name.c_str(), (unsigned)p);
                continue;
            }

            auto key = std::make_tuple(position, normal, uv);
            uint32_t baseVertex;
            if (auto it = vertexSets.find(key); it != vertexSets.end())
            {
                baseVertex = it->second;
            }
            else
            {
                baseVertex = (uint32_t)mesh.Vertices.size();
                vertexSets.emplace(key, baseVertex);
                mesh.Vertices.resize(baseVertex + position->count);
                for (cgltf_size v = 0; v < position->count; ++v)
                {
                    MeshVertex& vertex = mesh.Vertices[baseVertex + v];
                    cgltf_accessor_read_float(position, v, glm::value_ptr(vertex.Position), 3);
                    if (normal && v < normal->count) cgltf_accessor_read_float(normal, v, glm::value_ptr(vertex.Normal), 3);
                    if (uv && v < uv->count) cgltf_accessor_read_float(uv, v, glm::value_ptr(vertex.TexCoord), 2);
                }
            }

            SubMesh sub;
            sub.IndexOffset = (uint32_t)mesh.Indices.size();
            sub.MaterialIndex = prim.material ? (int32_t)cgltf_material_index(data, prim.material) : -1;
            sub.Extras = ReadExtras(prim.extras, file);

            if (prim.indices)
            {
                sub.IndexCount = (uint32_t)prim.indices->count;
                mesh.Indices.reserve(mesh.Indices.size() + sub.IndexCount);
                for (cgltf_size i = 0; i < prim.indices->count; ++i)
                    mesh.Indices.push_back(baseVertex + (uint32_t)cgltf_accessor_read_index(prim.indices, i));
            }
            else
            {
                sub.IndexCount = (uint32_t)position->count;
                for (cgltf_size i = 0; i < position->count; ++i)
                    mesh.Indices.push_back(baseVertex + (uint32_t)i);
            }

            mesh.SubMeshes.push_back(std::move(sub));
        }
        return true;
    }

    static void ReadNode(const cgltf_data* data, const cgltf_node& src, NodeData& node, const std::string& file)
    {
        node.Name = src.name ? src.name : "";
        node.Extras = ReadExtras(src.extras, file);
        node.MeshIndex = src.mesh ? (int32_t)cgltf_mesh_index(data, src.mesh) : -1;
        node.LightIndex = src.light ? (int32_t)cgltf_light_index(data, src.light) : -1;
        for (cgltf_size c = 0; c < src.children_count; ++c)
            node.Children.push_back((uint32_t)cgltf_node_index(data, src.children[c]));

        if (src.has_matrix)
        {
            DecomposeMatrix(glm::make_mat4(src.matrix), node.Translation, node.Rotation, node.Scale);
            return;
        }
        if (src.has_translation) node.Translation = glm::make_vec3(src.translation);
        if (src.has_rotation) node.Rotation = glm::quat(src.rotation[3], src.rotation[0], src.rotation[1], src.rotation[2]);
        if (src.has_scale) node.Scale = glm::make_vec3(src.scale);
    }

    static void DecomposeMatrix(const glm::mat4& m, glm::vec3& translation, glm::quat& rotation, glm::vec3& scale)
    {
        translation = glm::vec3(m[3]);
        glm::vec3 c0(m[0]), c1(m[1]), c2(m[2]);
        scale = glm::vec3(glm::length(c0), glm::length(c1), glm::length(c2));
        if (glm::dot(glm::cross(c0, c1), c2) < 0.0f) scale.x = -scale.x;

        glm::mat3 r(
            scale.x != 0.0f ? c0 / scale.x : c0,
            scale.y != 0.0f ? c1 / scale.y : c1,
            scale.z != 0.0f ? c2 / scale.z : c2);
        rotation = glm::normalize(glm::quat_cast(r));
    }

    // ---------------------------------------------------------------- Save

    enum : int
    {
        GL_UNSIGNED_SHORT = 5123,
        GL_UNSIGNED_INT = 5125,
        GL_FLOAT = 5126,
        GL_ARRAY_BUFFER = 34962,
        GL_ELEMENT_ARRAY_BUFFER = 34963,
        GL_TRIANGLES = 4,
    };

    struct Writer
    {
        bool EmbedExternalImages = false;
        std::filesystem::path OutputDirectory;
        std::filesystem::path SourceDirectory;
        std::vector<std::pair<std::filesystem::path, std::filesystem::path>> FileCopies;
        std::string Error;
        bool bUsesBasisu = false;
        bool bRequiresBasisu = false;

        std::vector<uint8_t> Blob;
        yyjson_mut_doc* Doc = nullptr;
        yyjson_mut_val* Accessors = nullptr;
        yyjson_mut_val* BufferViews = nullptr;

        ~Writer() { if (Doc) yyjson_mut_doc_free(Doc); }

        std::string Build(const AssetDocument& asset, const std::string& binUri)
        {
            Doc = yyjson_mut_doc_new(nullptr);
            yyjson_mut_val* root = yyjson_mut_obj(Doc);
            yyjson_mut_doc_set_root(Doc, root);

            // asset
            Json assetExtras = asset.Extras;
            const std::string key(ASSET_EXTRAS_KEY);
            assetExtras.Set(key + ".type", AssetTypeToString(asset.Type));
            assetExtras.Set(key + ".version", ASSET_FORMAT_VERSION);

            yyjson_mut_val* assetObj = yyjson_mut_obj_add_obj(Doc, root, "asset");
            yyjson_mut_obj_add_str(Doc, assetObj, "version", "2.0");
            std::string generator = std::string(ENGINE_NAME) + " " + std::to_string(ENGINE_MAJOR_VERSION) + "." +
                std::to_string(ENGINE_MINOR_VERSION) + "." + std::to_string(ENGINE_PATH_VERSION);
            yyjson_mut_obj_add_strncpy(Doc, assetObj, "generator", generator.data(), generator.size());
            AddExtras(assetObj, assetExtras);

            // scenes
            if (!asset.Scenes.empty())
            {
                int32_t defaultScene = asset.DefaultScene >= 0 && asset.DefaultScene < (int32_t)asset.Scenes.size() ? asset.DefaultScene : 0;
                yyjson_mut_obj_add_int(Doc, root, "scene", defaultScene);
                yyjson_mut_val* scenes = yyjson_mut_obj_add_arr(Doc, root, "scenes");
                for (const SceneData& scene : asset.Scenes)
                {
                    yyjson_mut_val* obj = yyjson_mut_arr_add_obj(Doc, scenes);
                    AddName(obj, scene.Name);
                    if (!scene.RootNodes.empty()) AddIndexArray(obj, "nodes", scene.RootNodes);
                    AddExtras(obj, scene.Extras);
                }
            }

            // nodes
            if (!asset.Nodes.empty())
            {
                yyjson_mut_val* nodes = yyjson_mut_obj_add_arr(Doc, root, "nodes");
                for (const NodeData& node : asset.Nodes)
                {
                    yyjson_mut_val* obj = yyjson_mut_arr_add_obj(Doc, nodes);
                    AddName(obj, node.Name);
                    if (node.MeshIndex >= 0) yyjson_mut_obj_add_int(Doc, obj, "mesh", node.MeshIndex);
                    if (node.LightIndex >= 0)
                    {
                        yyjson_mut_val* extensions = yyjson_mut_obj_add_obj(Doc, obj, "extensions");
                        yyjson_mut_val* lightRef = yyjson_mut_obj_add_obj(Doc, extensions, KHR_LIGHTS_PUNCTUAL);
                        yyjson_mut_obj_add_int(Doc, lightRef, "light", node.LightIndex);
                    }
                    if (!node.Children.empty()) AddIndexArray(obj, "children", node.Children);
                    if (node.Translation != glm::vec3(0.0f))
                        AddFloats(obj, "translation", glm::value_ptr(node.Translation), 3);
                    if (node.Rotation != glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
                    {
                        const float xyzw[4] = { node.Rotation.x, node.Rotation.y, node.Rotation.z, node.Rotation.w };
                        AddFloats(obj, "rotation", xyzw, 4);
                    }
                    if (node.Scale != glm::vec3(1.0f))
                        AddFloats(obj, "scale", glm::value_ptr(node.Scale), 3);
                    AddExtras(obj, node.Extras);
                }
            }

            Accessors = yyjson_mut_arr(Doc);
            BufferViews = yyjson_mut_arr(Doc);
            SourceDirectory = asset.SourceDirectory;

            // materials
            if (!asset.Materials.empty())
            {
                yyjson_mut_val* materials = yyjson_mut_obj_add_arr(Doc, root, "materials");
                for (const MaterialData& material : asset.Materials)
                    WriteMaterial(yyjson_mut_arr_add_obj(Doc, materials), material);
            }

            // textures / images / samplers
            if (!asset.Textures.empty())
            {
                yyjson_mut_val* textures = yyjson_mut_obj_add_arr(Doc, root, "textures");
                for (const TextureData& texture : asset.Textures)
                {
                    yyjson_mut_val* obj = yyjson_mut_arr_add_obj(Doc, textures);
                    AddName(obj, texture.Name);
                    if (texture.ImageIndex >= 0) yyjson_mut_obj_add_int(Doc, obj, "source", texture.ImageIndex);
                    if (texture.SamplerIndex >= 0) yyjson_mut_obj_add_int(Doc, obj, "sampler", texture.SamplerIndex);
                    if (texture.BasisuImageIndex >= 0)
                    {
                        yyjson_mut_val* extensions = yyjson_mut_obj_add_obj(Doc, obj, "extensions");
                        yyjson_mut_val* basisu = yyjson_mut_obj_add_obj(Doc, extensions, KHR_TEXTURE_BASISU);
                        yyjson_mut_obj_add_int(Doc, basisu, "source", texture.BasisuImageIndex);
                        bUsesBasisu = true;
                        // Without a regular source, loaders that lack the extension cannot show the texture.
                        if (texture.ImageIndex < 0) bRequiresBasisu = true;
                    }
                    AddExtras(obj, texture.Extras);
                }
            }
            if (!asset.Images.empty())
            {
                yyjson_mut_val* images = yyjson_mut_obj_add_arr(Doc, root, "images");
                for (const ImageData& image : asset.Images)
                {
                    if (!WriteImage(yyjson_mut_arr_add_obj(Doc, images), image))
                        return {};
                }
            }
            if (!asset.Samplers.empty())
            {
                yyjson_mut_val* samplers = yyjson_mut_obj_add_arr(Doc, root, "samplers");
                for (const SamplerData& sampler : asset.Samplers)
                {
                    yyjson_mut_val* obj = yyjson_mut_arr_add_obj(Doc, samplers);
                    AddName(obj, sampler.Name);
                    if (sampler.MagFilter) yyjson_mut_obj_add_int(Doc, obj, "magFilter", sampler.MagFilter);
                    if (sampler.MinFilter) yyjson_mut_obj_add_int(Doc, obj, "minFilter", sampler.MinFilter);
                    if (sampler.WrapS != SamplerData::REPEAT) yyjson_mut_obj_add_int(Doc, obj, "wrapS", sampler.WrapS);
                    if (sampler.WrapT != SamplerData::REPEAT) yyjson_mut_obj_add_int(Doc, obj, "wrapT", sampler.WrapT);
                    AddExtras(obj, sampler.Extras);
                }
            }

            // meshes (+ accessors / bufferViews / binary data)
            if (!asset.Meshes.empty())
            {
                yyjson_mut_val* meshes = yyjson_mut_obj_add_arr(Doc, root, "meshes");
                for (const MeshData& mesh : asset.Meshes)
                    WriteMesh(yyjson_mut_arr_add_obj(Doc, meshes), mesh);
            }

            // lights
            if (!asset.Lights.empty())
            {
                yyjson_mut_val* extensions = yyjson_mut_obj_add_obj(Doc, root, "extensions");
                yyjson_mut_val* punctual = yyjson_mut_obj_add_obj(Doc, extensions, KHR_LIGHTS_PUNCTUAL);
                yyjson_mut_val* lights = yyjson_mut_obj_add_arr(Doc, punctual, "lights");
                for (const LightData& light : asset.Lights)
                    WriteLight(yyjson_mut_arr_add_obj(Doc, lights), light);
            }

            if (bUsesBasisu || !asset.Lights.empty())
            {
                yyjson_mut_val* used = yyjson_mut_obj_add_arr(Doc, root, "extensionsUsed");
                if (bUsesBasisu) yyjson_mut_arr_add_str(Doc, used, KHR_TEXTURE_BASISU);
                if (!asset.Lights.empty()) yyjson_mut_arr_add_str(Doc, used, KHR_LIGHTS_PUNCTUAL);
                if (bRequiresBasisu)
                {
                    yyjson_mut_val* required = yyjson_mut_obj_add_arr(Doc, root, "extensionsRequired");
                    yyjson_mut_arr_add_str(Doc, required, KHR_TEXTURE_BASISU);
                }
            }

            if (yyjson_mut_arr_size(Accessors) > 0)
                yyjson_mut_obj_add_val(Doc, root, "accessors", Accessors);
            if (yyjson_mut_arr_size(BufferViews) > 0)
            {
                yyjson_mut_obj_add_val(Doc, root, "bufferViews", BufferViews);
                yyjson_mut_val* buffers = yyjson_mut_obj_add_arr(Doc, root, "buffers");
                yyjson_mut_val* buffer = yyjson_mut_arr_add_obj(Doc, buffers);
                yyjson_mut_obj_add_uint(Doc, buffer, "byteLength", Blob.size());
                if (!binUri.empty())
                {
                    std::string uri = EncodeUri(binUri);
                    yyjson_mut_obj_add_strncpy(Doc, buffer, "uri", uri.data(), uri.size());
                }
            }

            size_t len = 0;
            yyjson_write_flag flags = binUri.empty() ? 0 : YYJSON_WRITE_PRETTY_TWO_SPACES;
            char* text = yyjson_mut_write(Doc, flags, &len);
            if (!text) return {};
            std::string out(text, len);
            free(text);
            return out;
        }

        void WriteLight(yyjson_mut_val* obj, const LightData& light)
        {
            AddName(obj, light.Name);
            const char* type = light.Type == ELightType::Directional ? "directional" : light.Type == ELightType::Spot ? "spot" : "point";
            yyjson_mut_obj_add_str(Doc, obj, "type", type);
            if (light.Color != glm::vec3(1.0f)) AddFloats(obj, "color", glm::value_ptr(light.Color), 3);
            if (light.Intensity != 1.0f) yyjson_mut_obj_add_float(Doc, obj, "intensity", light.Intensity);
            if (light.Range > 0.0f && light.Type != ELightType::Directional) yyjson_mut_obj_add_float(Doc, obj, "range", light.Range);
            if (light.Type == ELightType::Spot)
            {
                yyjson_mut_val* spot = yyjson_mut_obj_add_obj(Doc, obj, "spot");
                if (light.InnerConeAngle != 0.0f) yyjson_mut_obj_add_float(Doc, spot, "innerConeAngle", light.InnerConeAngle);
                yyjson_mut_obj_add_float(Doc, spot, "outerConeAngle", light.OuterConeAngle);
            }
            Json extras = light.Extras;
            if (!light.bCastShadows) extras.Set(std::string(ASSET_EXTRAS_KEY) + ".castShadows", false);
            AddExtras(obj, extras);
        }

        void WriteMaterial(yyjson_mut_val* obj, const MaterialData& mat)
        {
            AddName(obj, mat.Name);

            yyjson_mut_val* pbr = yyjson_mut_obj_add_obj(Doc, obj, "pbrMetallicRoughness");
            if (mat.BaseColorFactor != glm::vec4(1.0f)) AddFloats(pbr, "baseColorFactor", glm::value_ptr(mat.BaseColorFactor), 4);
            AddTextureRef(pbr, "baseColorTexture", mat.BaseColorTexture, nullptr);
            if (mat.MetallicFactor != 1.0f) yyjson_mut_obj_add_float(Doc, pbr, "metallicFactor", mat.MetallicFactor);
            if (mat.RoughnessFactor != 1.0f) yyjson_mut_obj_add_float(Doc, pbr, "roughnessFactor", mat.RoughnessFactor);
            AddTextureRef(pbr, "metallicRoughnessTexture", mat.MetallicRoughnessTexture, nullptr);

            AddTextureRef(obj, "normalTexture", mat.NormalTexture, "scale");
            AddTextureRef(obj, "occlusionTexture", mat.OcclusionTexture, "strength");
            AddTextureRef(obj, "emissiveTexture", mat.EmissiveTexture, nullptr);
            if (mat.EmissiveFactor != glm::vec3(0.0f)) AddFloats(obj, "emissiveFactor", glm::value_ptr(mat.EmissiveFactor), 3);
            if (mat.AlphaMode == EAlphaMode::Mask) yyjson_mut_obj_add_str(Doc, obj, "alphaMode", "MASK");
            if (mat.AlphaMode == EAlphaMode::Blend) yyjson_mut_obj_add_str(Doc, obj, "alphaMode", "BLEND");
            if (mat.AlphaMode == EAlphaMode::Mask && mat.AlphaCutoff != 0.5f)
                yyjson_mut_obj_add_float(Doc, obj, "alphaCutoff", mat.AlphaCutoff);
            if (mat.DoubleSided) yyjson_mut_obj_add_bool(Doc, obj, "doubleSided", true);

            Json extras = mat.Extras;
            const std::string key(ASSET_EXTRAS_KEY);
            if (mat.Shader != DEFAULT_MATERIAL_SHADER) extras.Set(key + ".shader", mat.Shader);
            if (!mat.Params.IsEmpty()) extras.Set(key + ".params", mat.Params);
            AddExtras(obj, extras);
        }

        void AddTextureRef(yyjson_mut_val* obj, const char* key, const TextureRef& ref, const char* scaleKey)
        {
            if (!ref.IsSet()) return;
            yyjson_mut_val* info = yyjson_mut_obj_add_obj(Doc, obj, key);
            yyjson_mut_obj_add_int(Doc, info, "index", ref.TextureIndex);
            if (ref.TexCoord != 0) yyjson_mut_obj_add_uint(Doc, info, "texCoord", ref.TexCoord);
            if (scaleKey && ref.Scale != 1.0f) yyjson_mut_obj_add_float(Doc, info, scaleKey, ref.Scale);
        }

        bool WriteImage(yyjson_mut_val* obj, const ImageData& image)
        {
            AddName(obj, image.Name);

            if (image.IsEmbedded() || EmbedExternalImages)
            {
                std::vector<uint8_t> fileBytes;
                const std::vector<uint8_t>* bytes = &image.Data;
                std::string mimeType = image.MimeType;
                if (!image.IsEmbedded())
                {
                    std::filesystem::path source = SourceDirectory / image.Uri;
                    if (!ReadBinaryFile(source, fileBytes))
                    {
                        Error = "cannot read image " + source.string();
                        return false;
                    }
                    bytes = &fileBytes;
                    if (mimeType.empty()) mimeType = MimeTypeFromExtension(source);
                    if (mimeType.empty())
                    {
                        Error = "unknown image type " + source.string();
                        return false;
                    }
                }
                int view = AddBufferView(bytes->data(), bytes->size(), 0);
                yyjson_mut_obj_add_int(Doc, obj, "bufferView", view);
                yyjson_mut_obj_add_strncpy(Doc, obj, "mimeType", mimeType.data(), mimeType.size());
            }
            else
            {
                std::string uri = EncodeUri(image.Uri);
                yyjson_mut_obj_add_strncpy(Doc, obj, "uri", uri.data(), uri.size());
                if (!image.MimeType.empty())
                    yyjson_mut_obj_add_strncpy(Doc, obj, "mimeType", image.MimeType.data(), image.MimeType.size());

                // Keep the relative path valid when saving somewhere else.
                if (!SourceDirectory.empty())
                {
                    std::error_code ec;
                    std::filesystem::path from = SourceDirectory / image.Uri;
                    std::filesystem::path to = OutputDirectory / image.Uri;
                    if (!std::filesystem::equivalent(from, to, ec) && std::filesystem::exists(from))
                        FileCopies.emplace_back(from, to);
                }
            }
            AddExtras(obj, image.Extras);
            return true;
        }

        static bool ReadBinaryFile(const std::filesystem::path& path, std::vector<uint8_t>& out)
        {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f) return false;
            out.resize((size_t)f.tellg());
            f.seekg(0);
            f.read((char*)out.data(), (std::streamsize)out.size());
            return f.good() || f.eof();
        }

        static std::string MimeTypeFromExtension(const std::filesystem::path& path)
        {
            std::string ext = path.extension().string();
            for (char& c : ext) c = (char)std::tolower((unsigned char)c);
            if (ext == ".png") return "image/png";
            if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
            if (ext == ".ktx2") return "image/ktx2";
            if (ext == ".webp") return "image/webp";
            return {};
        }

        void WriteMesh(yyjson_mut_val* obj, const MeshData& mesh)
        {
            AddName(obj, mesh.Name);
            yyjson_mut_val* primitives = yyjson_mut_obj_add_arr(Doc, obj, "primitives");

            if (!mesh.Vertices.empty() && !mesh.SubMeshes.empty())
            {
                const size_t count = mesh.Vertices.size();
                std::vector<glm::vec3> positions(count), normals(count);
                std::vector<glm::vec2> uvs(count);
                glm::vec3 minPos(std::numeric_limits<float>::max()), maxPos(std::numeric_limits<float>::lowest());
                for (size_t i = 0; i < count; ++i)
                {
                    positions[i] = mesh.Vertices[i].Position;
                    normals[i] = mesh.Vertices[i].Normal;
                    uvs[i] = mesh.Vertices[i].TexCoord;
                    minPos = glm::min(minPos, positions[i]);
                    maxPos = glm::max(maxPos, positions[i]);
                }

                int posView = AddBufferView(positions.data(), positions.size() * sizeof(glm::vec3), GL_ARRAY_BUFFER);
                int nrmView = AddBufferView(normals.data(), normals.size() * sizeof(glm::vec3), GL_ARRAY_BUFFER);
                int uvView = AddBufferView(uvs.data(), uvs.size() * sizeof(glm::vec2), GL_ARRAY_BUFFER);

                int posAcc = AddAccessor(posView, 0, GL_FLOAT, count, "VEC3", &minPos, &maxPos);
                int nrmAcc = AddAccessor(nrmView, 0, GL_FLOAT, count, "VEC3");
                int uvAcc = AddAccessor(uvView, 0, GL_FLOAT, count, "VEC2");

                // 16-bit indices when every vertex fits, as most exporters do.
                const bool shortIndices = count <= 0xFFFF;
                int indexView;
                if (shortIndices)
                {
                    std::vector<uint16_t> indices(mesh.Indices.begin(), mesh.Indices.end());
                    indexView = AddBufferView(indices.data(), indices.size() * sizeof(uint16_t), GL_ELEMENT_ARRAY_BUFFER);
                }
                else
                {
                    indexView = AddBufferView(mesh.Indices.data(), mesh.Indices.size() * sizeof(uint32_t), GL_ELEMENT_ARRAY_BUFFER);
                }
                const size_t indexSize = shortIndices ? sizeof(uint16_t) : sizeof(uint32_t);

                for (const SubMesh& sub : mesh.SubMeshes)
                {
                    yyjson_mut_val* prim = yyjson_mut_arr_add_obj(Doc, primitives);
                    yyjson_mut_val* attributes = yyjson_mut_obj_add_obj(Doc, prim, "attributes");
                    yyjson_mut_obj_add_int(Doc, attributes, "POSITION", posAcc);
                    yyjson_mut_obj_add_int(Doc, attributes, "NORMAL", nrmAcc);
                    yyjson_mut_obj_add_int(Doc, attributes, "TEXCOORD_0", uvAcc);
                    int indexAcc = AddAccessor(indexView, sub.IndexOffset * indexSize,
                        shortIndices ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, sub.IndexCount, "SCALAR");
                    yyjson_mut_obj_add_int(Doc, prim, "indices", indexAcc);
                    if (sub.MaterialIndex >= 0) yyjson_mut_obj_add_int(Doc, prim, "material", sub.MaterialIndex);
                    yyjson_mut_obj_add_int(Doc, prim, "mode", GL_TRIANGLES);
                    AddExtras(prim, sub.Extras);
                }
            }
            AddExtras(obj, mesh.Extras);
        }

        int AddBufferView(const void* bytes, size_t size, int target)
        {
            const size_t offset = Blob.size();
            Blob.insert(Blob.end(), (const uint8_t*)bytes, (const uint8_t*)bytes + size);
            while (Blob.size() % 4 != 0) Blob.push_back(0);

            yyjson_mut_val* view = yyjson_mut_arr_add_obj(Doc, BufferViews);
            yyjson_mut_obj_add_int(Doc, view, "buffer", 0);
            yyjson_mut_obj_add_uint(Doc, view, "byteOffset", offset);
            yyjson_mut_obj_add_uint(Doc, view, "byteLength", size);
            if (target) yyjson_mut_obj_add_int(Doc, view, "target", target);
            return (int)yyjson_mut_arr_size(BufferViews) - 1;
        }

        int AddAccessor(int view, size_t byteOffset, int componentType, size_t count, const char* type,
            const glm::vec3* minValue = nullptr, const glm::vec3* maxValue = nullptr)
        {
            yyjson_mut_val* acc = yyjson_mut_arr_add_obj(Doc, Accessors);
            yyjson_mut_obj_add_int(Doc, acc, "bufferView", view);
            if (byteOffset) yyjson_mut_obj_add_uint(Doc, acc, "byteOffset", byteOffset);
            yyjson_mut_obj_add_int(Doc, acc, "componentType", componentType);
            yyjson_mut_obj_add_uint(Doc, acc, "count", count);
            yyjson_mut_obj_add_str(Doc, acc, "type", type);
            if (minValue && maxValue)
            {
                AddFloats(acc, "min", glm::value_ptr(*minValue), 3);
                AddFloats(acc, "max", glm::value_ptr(*maxValue), 3);
            }
            return (int)yyjson_mut_arr_size(Accessors) - 1;
        }

        void AddName(yyjson_mut_val* obj, const std::string& name)
        {
            if (!name.empty()) yyjson_mut_obj_add_strncpy(Doc, obj, "name", name.data(), name.size());
        }

        void AddExtras(yyjson_mut_val* obj, const Json& extras)
        {
            if (!extras.IsEmpty())
                yyjson_mut_obj_add_val(Doc, obj, "extras", yyjson_mut_val_mut_copy(Doc, extras.Root()));
        }

        void AddFloats(yyjson_mut_val* obj, const char* key, const float* values, size_t count)
        {
            yyjson_mut_val* arr = yyjson_mut_obj_add_arr(Doc, obj, key);
            for (size_t i = 0; i < count; ++i) yyjson_mut_arr_add_float(Doc, arr, values[i]);
        }

        void AddIndexArray(yyjson_mut_val* obj, const char* key, const std::vector<uint32_t>& values)
        {
            yyjson_mut_val* arr = yyjson_mut_obj_add_arr(Doc, obj, key);
            for (uint32_t v : values) yyjson_mut_arr_add_uint(Doc, arr, v);
        }

        static std::string EncodeUri(const std::string& s)
        {
            static const char* hex = "0123456789ABCDEF";
            std::string out;
            for (unsigned char c : s)
            {
                if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') out += (char)c;
                else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
            }
            return out;
        }
    };

    static void WriteGlb(std::ofstream& f, const std::string& json, const std::vector<uint8_t>& blob)
    {
        auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };

        const uint32_t jsonPadded = (uint32_t)((json.size() + 3) & ~size_t(3));
        const uint32_t binPadded = (uint32_t)((blob.size() + 3) & ~size_t(3));
        uint32_t total = 12 + 8 + jsonPadded;
        if (!blob.empty()) total += 8 + binPadded;

        u32(0x46546C67); // "glTF"
        u32(2);
        u32(total);

        u32(jsonPadded);
        u32(0x4E4F534A); // "JSON"
        f.write(json.data(), (std::streamsize)json.size());
        for (size_t i = json.size(); i < jsonPadded; ++i) f.put(' ');

        if (!blob.empty())
        {
            u32(binPadded);
            u32(0x004E4942); // "BIN\0"
            f.write((const char*)blob.data(), (std::streamsize)blob.size());
            for (size_t i = blob.size(); i < binPadded; ++i) f.put('\0');
        }
    }

    // Writes to "<path>.tmp" and renames, so a failed save never leaves a half-written asset.
    template <typename Fn>
    static bool WriteFileAtomic(const std::filesystem::path& path, Fn&& write)
    {
        std::filesystem::path tmp = path;
        tmp += ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            write(f);
            if (!f.good()) return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (ec)
        {
            std::filesystem::remove(tmp, ec);
            return false;
        }
        return true;
    }
};
