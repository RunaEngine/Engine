#pragma once

// Ray casts against CPU mesh data (Asset module), used for selection. No GPU or renderer dependency.

#include "Runtime/Asset/AssetDocument.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

class SceneRayCast
{
public:
    // Tests in the mesh's local space (no per-vertex transform), with a bounding box rejection first.
    // Returns the world-space distance to the closest hit, or float max.
    static float Mesh(const MeshData& mesh, const glm::mat4& world, const glm::vec3& origin, const glm::vec3& direction)
    {
        constexpr float NO_HIT = std::numeric_limits<float>::max();
        if (mesh.Vertices.empty()) return NO_HIT;

        const glm::mat4 inverse = glm::inverse(world);
        const glm::vec3 localOrigin = glm::vec3(inverse * glm::vec4(origin, 1.0f));
        const glm::vec3 localDirection = glm::vec3(inverse * glm::vec4(direction, 0.0f));

        glm::vec3 minBound(std::numeric_limits<float>::max()), maxBound(std::numeric_limits<float>::lowest());
        for (const MeshVertex& v : mesh.Vertices)
        {
            minBound = glm::min(minBound, v.Position);
            maxBound = glm::max(maxBound, v.Position);
        }
        if (!HitsBox(localOrigin, localDirection, minBound, maxBound)) return NO_HIT;

        float bestT = NO_HIT;
        for (const SubMesh& sub : mesh.SubMeshes)
        {
            for (uint32_t i = 0; i + 2 < sub.IndexCount; i += 3)
            {
                const uint32_t* tri = &mesh.Indices[sub.IndexOffset + i];
                float t;
                if (Triangle(localOrigin, localDirection, mesh.Vertices[tri[0]].Position,
                        mesh.Vertices[tri[1]].Position, mesh.Vertices[tri[2]].Position, t) && t < bestT)
                    bestT = t;
            }
        }
        if (bestT == NO_HIT) return NO_HIT;

        const glm::vec3 hitWorld = glm::vec3(world * glm::vec4(localOrigin + localDirection * bestT, 1.0f));
        return glm::length(hitWorld - origin);
    }

    static bool HitsBox(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& minBound, const glm::vec3& maxBound)
    {
        float tMin = 0.0f, tMax = std::numeric_limits<float>::max();
        for (int axis = 0; axis < 3; ++axis)
        {
            if (std::abs(direction[axis]) < 1e-8f)
            {
                if (origin[axis] < minBound[axis] || origin[axis] > maxBound[axis]) return false;
                continue;
            }
            float t1 = (minBound[axis] - origin[axis]) / direction[axis];
            float t2 = (maxBound[axis] - origin[axis]) / direction[axis];
            if (t1 > t2) std::swap(t1, t2);
            tMin = std::max(tMin, t1);
            tMax = std::min(tMax, t2);
            if (tMin > tMax) return false;
        }
        return true;
    }

    // Möller–Trumbore, both faces.
    static bool Triangle(const glm::vec3& origin, const glm::vec3& direction,
        const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, float& outT)
    {
        const glm::vec3 e1 = b - a;
        const glm::vec3 e2 = c - a;
        const glm::vec3 p = glm::cross(direction, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-10f) return false;
        const float invDet = 1.0f / det;
        const glm::vec3 s = origin - a;
        const float u = glm::dot(s, p) * invDet;
        if (u < 0.0f || u > 1.0f) return false;
        const glm::vec3 q = glm::cross(s, e1);
        const float v = glm::dot(direction, q) * invDet;
        if (v < 0.0f || u + v > 1.0f) return false;
        outT = glm::dot(e2, q) * invDet;
        return outT > 0.0f;
    }
};
