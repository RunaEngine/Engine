#pragma once

// Position / rotation / scale of a scene object. No GPU or renderer dependency.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

struct Transform
{
    glm::vec3 Position = glm::vec3(0.0f);
    glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::vec3 Scale = glm::vec3(1.0f);

    glm::mat4 ToMatrix() const
    {
        glm::mat4 m = glm::mat4_cast(Rotation);
        m[0] *= Scale.x;
        m[1] *= Scale.y;
        m[2] *= Scale.z;
        m[3] = glm::vec4(Position, 1.0f);
        return m;
    }

    // Decomposes a translation * rotation * scale matrix (no shear).
    void FromMatrix(const glm::mat4& m)
    {
        Position = glm::vec3(m[3]);
        glm::vec3 c0(m[0]), c1(m[1]), c2(m[2]);
        Scale = glm::vec3(glm::length(c0), glm::length(c1), glm::length(c2));
        if (glm::dot(glm::cross(c0, c1), c2) < 0.0f) Scale.x = -Scale.x;
        const glm::mat3 r(
            Scale.x != 0.0f ? c0 / Scale.x : c0,
            Scale.y != 0.0f ? c1 / Scale.y : c1,
            Scale.z != 0.0f ? c2 / Scale.z : c2);
        Rotation = glm::normalize(glm::quat_cast(r));
    }
};
