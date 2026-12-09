#pragma once

#include <cstdint>
#include <cstddef>
#include <cmath>

struct Vector3 {
    float x, y, z;
    Vector3() : x(0), y(0), z(0) {}
    Vector3(float x, float y, float z) : x(x), y(y), z(z) {}
    Vector3 operator+(const Vector3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vector3 operator-(const Vector3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vector3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vector3 operator*(const Vector3& o) const { return {x * o.x, y * o.y, z * o.z}; }
    float dot(const Vector3& o) const { return x * o.x + y * o.y + z * o.z; }
    float length() const { return sqrtf(x * x + y * y + z * z); }
    Vector3 normalize() const { float l = length(); return l > 0 ? Vector3(x / l, y / l, z / l) : *this; }
};

struct Matrix4x4 {
    float m[4][4];
    Matrix4x4() { memset(m, 0, sizeof m); }
    static Matrix4x4 identity() {
        Matrix4x4 r;
        r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.0f;
        return r;
    }
    Matrix4x4 operator*(const Matrix4x4& o) const {
        Matrix4x4 r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                for (int k = 0; k < 4; ++k)
                    r.m[i][j] += m[i][k] * o.m[k][j];
        return r;
    }
    Vector3 multiply(const Vector3& v) const {
        float w = m[3][0] * v.x + m[3][1] * v.y + m[3][2] * v.z + m[3][3];
        if (w == 0.0f) return {0, 0, 0};
        return {
            (m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z + m[0][3]) / w,
            (m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z + m[1][3]) / w,
            (m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z + m[2][3]) / w
        };
    }
};

struct Viewport {
    int width = 1920;
    int height = 1080;
};

struct ScreenPos {
    float x, y;
    bool onScreen;
};

struct Vector4 {
    float x, y, z, w;
};

static Matrix4x4 extractVP(void* mem, uint64_t base, mem::IMemory& reader) {
    Matrix4x4 vp;
    uint64_t addr = base + 0x0;
    if (!reader.ReadRaw(addr, vp.m, sizeof vp.m)) return Matrix4x4::identity();
    return vp;
}

static ScreenPos worldToScreen(const Vector3& worldPos, const Matrix4x4& vp, const Viewport& vpRect) {
    Vector4 clipSpace;
    clipSpace.x = worldPos.x * vp.m[0][0] + worldPos.y * vp.m[1][0] + worldPos.z * vp.m[2][0] + vp.m[3][0];
    clipSpace.y = worldPos.x * vp.m[0][1] + worldPos.y * vp.m[1][1] + worldPos.z * vp.m[2][1] + vp.m[3][1];
    clipSpace.z = worldPos.x * vp.m[0][2] + worldPos.y * vp.m[1][2] + worldPos.z * vp.m[2][2] + vp.m[3][2];
    clipSpace.w = worldPos.x * vp.m[0][3] + worldPos.y * vp.m[1][3] + worldPos.z * vp.m[2][3] + vp.m[3][3];

    if (clipSpace.w < 0.001f) return {0, 0, false};

    float nx = clipSpace.x / clipSpace.w;
    float ny = clipSpace.y / clipSpace.w;

    float sx = (nx * 0.5f + 0.5f) * vpRect.width;
    float sy = (-ny * 0.5f + 0.5f) * vpRect.height;

    bool onScreen = (sx >= 0 && sx <= vpRect.width && sy >= 0 && sy <= vpRect.height);
    return {sx, sy, onScreen};
}

static Vector3 lerp(const Vector3& a, const Vector3& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

static float distance(const Vector3& a, const Vector3& b) {
    return (a - b).length();
}
