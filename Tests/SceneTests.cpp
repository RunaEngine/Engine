// Scene math tests: transform decomposition and selection ray casts, without a GPU.
// Usage: RunaSceneTests <path/to/cube.glb>

#include "Runtime/Asset/GltfSerializer.hpp"
#include "Runtime/Scene/SceneRayCast.hpp"
#include "Runtime/Scene/Transform.hpp"
#include <glm/gtc/epsilon.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstdio>

static int GFailures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++GFailures;                                                         \
        }                                                                        \
    } while (0)

static bool Near(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }

static bool NearMatrix(const glm::mat4& a, const glm::mat4& b)
{
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!Near(a[c][r], b[c][r], 1e-4f)) return false;
    return true;
}

static void TestTransform()
{
    Transform t;
    t.Position = glm::vec3(1.0f, -2.0f, 3.5f);
    t.Rotation = glm::normalize(glm::quat(glm::radians(glm::vec3(30.0f, 45.0f, -60.0f))));
    t.Scale = glm::vec3(2.0f, 0.5f, 3.0f);

    Transform back;
    back.FromMatrix(t.ToMatrix());
    CHECK(NearMatrix(back.ToMatrix(), t.ToMatrix()));
    CHECK(Near(back.Scale.x, 2.0f) && Near(back.Scale.y, 0.5f) && Near(back.Scale.z, 3.0f));
    CHECK(glm::all(glm::epsilonEqual(back.Position, t.Position, 1e-5f)));

    // Mirrored (negative) scale survives as a negative X scale with the same matrix.
    t.Scale = glm::vec3(-1.0f, 1.0f, 1.0f);
    back.FromMatrix(t.ToMatrix());
    CHECK(NearMatrix(back.ToMatrix(), t.ToMatrix()));
}

static void TestRayCast(const MeshData& cube)
{
    // cube.glb spans [-0.5, 0.5]; scaled by 2 and placed at (0, 1, -6) its front face is at z = -5.
    const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, -6.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
    const glm::vec3 origin(0.0f, 1.0f, 0.0f);

    CHECK(Near(SceneRayCast::Mesh(cube, world, origin, glm::vec3(0.0f, 0.0f, -1.0f)), 5.0f));
    CHECK(SceneRayCast::Mesh(cube, world, origin, glm::vec3(0.0f, 1.0f, 0.0f)) == std::numeric_limits<float>::max());
    CHECK(SceneRayCast::Mesh(cube, world, origin, glm::vec3(0.0f, 0.0f, 1.0f)) == std::numeric_limits<float>::max()); // behind

    // Ray grazing past the side misses; just inside hits.
    CHECK(SceneRayCast::Mesh(cube, world, glm::vec3(1.01f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)) == std::numeric_limits<float>::max());
    CHECK(Near(SceneRayCast::Mesh(cube, world, glm::vec3(0.99f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)), 5.0f));

    // Rotated 45 degrees around Y: the nearest point is an edge at 6 - sqrt(2).
    const glm::mat4 rotated = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, -6.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(45.0f), glm::vec3(0.0f, 1.0f, 0.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
    CHECK(Near(SceneRayCast::Mesh(cube, rotated, origin, glm::vec3(0.0f, 0.0f, -1.0f)), 6.0f - std::sqrt(2.0f), 1e-3f));

    // Non-uniform scale: distance is measured in world space, not in the mesh's local space.
    const glm::mat4 tall = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -6.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 10.0f, 4.0f));
    CHECK(Near(SceneRayCast::Mesh(cube, tall, glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)), 4.0f));
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <cube.glb>\n", argv[0]);
        return 2;
    }

    TestTransform();

    AssetDocument cube;
    CHECK(GltfSerializer::Load(argv[1], cube));
    if (cube.Meshes.size() == 1)
        TestRayCast(cube.Meshes[0]);

    if (GFailures == 0) std::printf("SceneTests: all passed\n");
    else std::fprintf(stderr, "SceneTests: %d failure(s)\n", GFailures);
    return GFailures == 0 ? 0 : 1;
}
