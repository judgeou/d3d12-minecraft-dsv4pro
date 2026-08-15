#pragma once
#include "common.h"

struct float2 { float x = 0, y = 0; };
struct float3 {
    float x = 0, y = 0, z = 0;
    float3() = default;
    float3(float a, float b, float c) : x(a), y(b), z(c) {}
    float3 operator+(const float3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    float3 operator-(const float3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    float3 operator*(float s) const { return { x * s, y * s, z * s }; }
    float3 operator/(float s) const { return { x / s, y / s, z / s }; }
    float3& operator+=(const float3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    float3& operator-=(const float3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    float3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
};
inline float3 operator*(float s, const float3& v) { return { v.x * s, v.y * s, v.z * s }; }
inline float Dot(const float3& a, const float3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float3 Cross(const float3& a, const float3& b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline float3 Normalize(const float3& v) {
    float len = sqrtf(Dot(v, v));
    return len > 1e-8f ? v / len : float3(0, 1, 0);
}
inline float Length(const float3& v) { return sqrtf(Dot(v, v)); }
inline float3 Lerp(const float3& a, const float3& b, float t) { return a + (b - a) * t; }

// Column-major 4x4 matrix: m[column][row].
struct mat4 {
    float m[4][4] = { {1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1} };
    static mat4 Identity() { return mat4(); }
};

inline mat4 MatMul(const mat4& a, const mat4& b) {
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++)
            r.m[c][rr] = a.m[0][rr] * b.m[c][0] + a.m[1][rr] * b.m[c][1] +
                         a.m[2][rr] * b.m[c][2] + a.m[3][rr] * b.m[c][3];
    return r;
}

// General 4x4 inverse (Gauss-Jordan), column-major in/out.
inline mat4 MatInverse(const mat4& m) {
    float a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) a[r][c] = m.m[c][r]; // to row-major
        for (int c = 0; c < 4; c++) a[r][4 + c] = (r == c) ? 1.0f : 0.0f;
    }
    for (int i = 0; i < 4; i++) {
        int piv = i;
        for (int j = i + 1; j < 4; j++)
            if (fabsf(a[j][i]) > fabsf(a[piv][i])) piv = j;
        if (fabsf(a[piv][i]) < 1e-8f) return mat4();
        if (piv != i) for (int k = 0; k < 8; k++) std::swap(a[i][k], a[piv][k]);
        float d = a[i][i];
        for (int k = 0; k < 8; k++) a[i][k] /= d;
        for (int j = 0; j < 4; j++) {
            if (j == i) continue;
            float f = a[j][i];
            if (f == 0.0f) continue;
            for (int k = 0; k < 8; k++) a[j][k] -= a[i][k] * f;
        }
    }
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++)
            r.m[c][rr] = a[rr][4 + c]; // inverse block, row-major -> column-major
    return r;
}

// Left-handed perspective projection.
inline mat4 PerspectiveFovLH(float fovYRadians, float aspect, float zn, float zf) {
    mat4 r;
    float yScale = 1.0f / tanf(fovYRadians * 0.5f);
    float xScale = yScale / aspect;
    r.m[0][0] = xScale;
    r.m[1][1] = yScale;
    r.m[2][2] = zf / (zf - zn);
    r.m[2][3] = 1.0f;
    r.m[3][2] = -zn * zf / (zf - zn);
    r.m[3][3] = 0.0f;
    return r;
}

// Left-handed off-center (asymmetric) perspective projection. The frustum's
// near rectangle is [left,right] x [bottom,top] at depth zn.
inline mat4 PerspectiveOffCenterLH(float left, float right, float bottom, float top, float zn, float zf) {
    mat4 r;
    r.m[0][0] = 2.0f * zn / (right - left);
    r.m[1][1] = 2.0f * zn / (top - bottom);
    r.m[2][0] = (left + right) / (left - right);
    r.m[2][1] = (top + bottom) / (bottom - top);
    r.m[2][2] = zf / (zf - zn);
    r.m[2][3] = 1.0f;
    r.m[3][2] = -zn * zf / (zf - zn);
    r.m[3][3] = 0.0f;
    return r;
}

// Transform a world-space point by a column-major mat4 (returns the xyz of the
// w=1 result, i.e. an affine transform).
inline float3 TransformPoint(const mat4& m, const float3& p) {
    float x = m.m[0][0] * p.x + m.m[1][0] * p.y + m.m[2][0] * p.z + m.m[3][0];
    float y = m.m[0][1] * p.x + m.m[1][1] * p.y + m.m[2][1] * p.z + m.m[3][1];
    float z = m.m[0][2] * p.x + m.m[1][2] * p.y + m.m[2][2] * p.z + m.m[3][2];
    return { x, y, z };
}

// Left-handed orthographic projection (for UI).
inline mat4 OrthoLH(float left, float right, float bottom, float top, float zn, float zf) {
    mat4 r;
    r.m[0][0] = 2.0f / (right - left);
    r.m[1][1] = 2.0f / (top - bottom);
    r.m[2][2] = 1.0f / (zf - zn);
    r.m[3][0] = -(right + left) / (right - left);
    r.m[3][1] = -(top + bottom) / (top - bottom);
    r.m[3][2] = -zn / (zf - zn);
    r.m[3][3] = 1.0f;
    return r;
}

// Left-handed look-at.
inline mat4 LookAtLH(const float3& eye, const float3& at, const float3& up) {
    float3 zaxis = Normalize(at - eye);
    float3 xaxis = Normalize(Cross(up, zaxis));
    float3 yaxis = Cross(zaxis, xaxis);
    mat4 r;
    r.m[0][0] = xaxis.x; r.m[1][0] = xaxis.y; r.m[2][0] = xaxis.z;
    r.m[0][1] = yaxis.x; r.m[1][1] = yaxis.y; r.m[2][1] = yaxis.z;
    r.m[0][2] = zaxis.x; r.m[1][2] = zaxis.y; r.m[2][2] = zaxis.z;
    r.m[3][0] = -Dot(xaxis, eye);
    r.m[3][1] = -Dot(yaxis, eye);
    r.m[3][2] = -Dot(zaxis, eye);
    r.m[3][3] = 1.0f;
    return r;
}

// Column-major transform helpers (used to compose the held-item model matrix).
inline mat4 TranslateMat(const float3& t) {
    mat4 r;
    r.m[3][0] = t.x;
    r.m[3][1] = t.y;
    r.m[3][2] = t.z;
    return r;
}

inline mat4 ScaleMat(float s) {
    mat4 r;
    r.m[0][0] = s;
    r.m[1][1] = s;
    r.m[2][2] = s;
    return r;
}

inline mat4 RotateXMat(float a) {
    mat4 r;
    float c = cosf(a), s = sinf(a);
    r.m[1][1] = c; r.m[1][2] = s;
    r.m[2][1] = -s; r.m[2][2] = c;
    return r;
}

inline mat4 RotateYMat(float a) {
    mat4 r;
    float c = cosf(a), s = sinf(a);
    r.m[0][0] = c; r.m[0][2] = -s;
    r.m[2][0] = s; r.m[2][2] = c;
    return r;
}

inline mat4 RotateZMat(float a) {
    mat4 r;
    float c = cosf(a), s = sinf(a);
    r.m[0][0] = c; r.m[0][1] = s;
    r.m[1][0] = -s; r.m[1][1] = c;
    return r;
}

struct Ray {
    float3 origin;
    float3 dir; // normalized
};
