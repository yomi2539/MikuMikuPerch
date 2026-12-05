// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
namespace mmp
{
struct Vec2
{
    float x = 0, y = 0;
};
struct Vec3
{
    float x = 0, y = 0, z = 0;
};
struct Vec4
{
    float x = 0, y = 0, z = 0, w = 0;
};
struct Quat
{
    float x = 0, y = 0, z = 0, w = 1;
};
inline Vec3 operator+(Vec3 a, Vec3 b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator-(Vec3 a)
{
    return {-a.x, -a.y, -a.z};
}
inline Vec3 operator*(Vec3 a, float b)
{
    return {a.x * b, a.y * b, a.z * b};
}
inline Vec3 operator*(float b, Vec3 a)
{
    return a * b;
}
inline Vec3 operator/(Vec3 a, float b)
{
    return a * (1 / b);
}
inline Vec3 &operator+=(Vec3 &a, Vec3 b)
{
    a = a + b;
    return a;
}
inline float Dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float Length(Vec3 v)
{
    return std::sqrt(Dot(v, v));
}
inline Vec3 Normalize(Vec3 v, Vec3 fallback = {0, 0, 1})
{
    float n = Length(v);
    return n > 1e-8f ? v / n : fallback;
}
inline Vec3 Lerp(Vec3 a, Vec3 b, float t)
{
    return a + (b - a) * t;
}
inline bool Finite(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline Quat Normalize(Quat q)
{
    float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n < 1e-8f)
        return {};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline Quat Conjugate(Quat q)
{
    return {-q.x, -q.y, -q.z, q.w};
}
inline Quat operator*(Quat a, Quat b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Vec3 Rotate(Quat q, Vec3 v)
{
    q = Normalize(q);
    Vec3 xyz{q.x, q.y, q.z};
    Vec3 t = Cross(xyz, v) * 2;
    return v + t * q.w + Cross(xyz, t);
}
inline Quat AxisAngle(Vec3 axis, float radians)
{
    axis = Normalize(axis);
    float s = std::sin(radians * .5f);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(radians * .5f)};
}
inline Quat EulerZXY(Vec3 degrees)
{
    constexpr float r = .0174532925199433f;
    return Normalize(AxisAngle({0, 1, 0}, degrees.y * r) * AxisAngle({1, 0, 0}, degrees.x * r) *
                     AxisAngle({0, 0, 1}, degrees.z * r));
}
inline Quat Nlerp(Quat a, Quat b, float t)
{
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0)
        b = {-b.x, -b.y, -b.z, -b.w};
    return Normalize({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                      a.w + (b.w - a.w) * t});
}
inline Quat SlerpRotation(Quat start, Quat end, float t)
{
    start=Normalize(start);end=Normalize(end);
    t=std::clamp(t,0.f,1.f);
    float cosine=start.x*end.x+start.y*end.y+start.z*end.z+start.w*end.w;
    if(cosine<0){end={-end.x,-end.y,-end.z,-end.w};cosine=-cosine;}
    if(cosine>.9995f)return Nlerp(start,end,t);
    const float angle=std::acos(std::clamp(cosine,-1.f,1.f));
    const float inverseSine=1.f/std::sin(angle);
    const float a=std::sin((1.f-t)*angle)*inverseSine,b=std::sin(t*angle)*inverseSine;
    return Normalize({a*start.x+b*end.x,a*start.y+b*end.y,a*start.z+b*end.z,a*start.w+b*end.w});
}
inline Quat FromTo(Vec3 a, Vec3 b)
{
    a = Normalize(a);
    b = Normalize(b);
    float d = Dot(a, b);
    if (d < -.99999f)
    {
        Vec3 axis = Cross(a, {1, 0, 0});
        if (Length(axis) < 1e-5f)
            axis = Cross(a, {0, 1, 0});
        return AxisAngle(axis, 3.141592653589793f);
    }
    Vec3 c = Cross(a, b);
    return Normalize({c.x, c.y, c.z, 1 + d});
}
struct Mat4
{
    std::array<float, 16> v{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float &At(int row, int col)
    {
        return v[size_t(col * 4 + row)];
    }
    float At(int row, int col) const
    {
        return v[size_t(col * 4 + row)];
    }
};
inline Mat4 operator*(const Mat4 &a, const Mat4 &b)
{
    Mat4 out;
    out.v.fill(0);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k)
                out.At(r, c) += a.At(r, k) * b.At(k, c);
    return out;
}
inline Vec3 TransformPoint(const Mat4 &m, Vec3 p)
{
    float w = m.At(3, 0) * p.x + m.At(3, 1) * p.y + m.At(3, 2) * p.z + m.At(3, 3);
    if (std::abs(w) < 1e-8f)
        w = 1;
    return {(m.At(0, 0) * p.x + m.At(0, 1) * p.y + m.At(0, 2) * p.z + m.At(0, 3)) / w,
            (m.At(1, 0) * p.x + m.At(1, 1) * p.y + m.At(1, 2) * p.z + m.At(1, 3)) / w,
            (m.At(2, 0) * p.x + m.At(2, 1) * p.y + m.At(2, 2) * p.z + m.At(2, 3)) / w};
}
inline Vec3 TransformVector(const Mat4 &m, Vec3 p)
{
    return {m.At(0, 0) * p.x + m.At(0, 1) * p.y + m.At(0, 2) * p.z,
            m.At(1, 0) * p.x + m.At(1, 1) * p.y + m.At(1, 2) * p.z,
            m.At(2, 0) * p.x + m.At(2, 1) * p.y + m.At(2, 2) * p.z};
}
inline Mat4 Transpose(const Mat4 &m)
{
    Mat4 out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out.At(r, c) = m.At(c, r);
    return out;
}
inline Mat4 Inverse(const Mat4 &m)
{
    double a[4][8]{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            a[r][c] = m.At(r, c);
            a[r][c + 4] = r == c ? 1 : 0;
        }
    for (int c = 0; c < 4; ++c)
    {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::abs(a[r][c]) > std::abs(a[pivot][c]))
                pivot = r;
        if (std::abs(a[pivot][c]) < 1e-12)
            throw std::runtime_error("singular transform");
        if (pivot != c)
            for (int k = 0; k < 8; ++k)
                std::swap(a[c][k], a[pivot][k]);
        double scale = a[c][c];
        for (double &value : a[c])
            value /= scale;
        for (int r = 0; r < 4; ++r)
            if (r != c)
            {
                double factor = a[r][c];
                for (int k = 0; k < 8; ++k)
                    a[r][k] -= factor * a[c][k];
            }
    }
    Mat4 out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out.At(r, c) = float(a[r][c + 4]);
    return out;
}
inline Mat4 TRS(Vec3 p, Quat q, Vec3 s)
{
    q = Normalize(q);
    Mat4 m;
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z,
          yz = q.y * q.z, wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    m.v = {(1 - 2 * (yy + zz)) * s.x,
           2 * (xy + wz) * s.x,
           2 * (xz - wy) * s.x,
           0,
           2 * (xy - wz) * s.y,
           (1 - 2 * (xx + zz)) * s.y,
           2 * (yz + wx) * s.y,
           0,
           2 * (xz + wy) * s.z,
           2 * (yz - wx) * s.z,
           (1 - 2 * (xx + yy)) * s.z,
           0,
           p.x,
           p.y,
           p.z,
           1};
    return m;
}
inline Mat4 MirrorX(Mat4 m)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if ((r == 0) != (c == 0))
                m.At(r, c) = -m.At(r, c);
    return m;
}
inline Vec3 MirrorX(Vec3 p)
{
    return {-p.x, p.y, p.z};
}
inline Quat MirrorX(Quat q)
{
    return {q.x, -q.y, -q.z, q.w};
}
inline Quat RotationOf(Mat4 m)
{
    float sx = Length({m.At(0, 0), m.At(1, 0), m.At(2, 0)}),
          sy = Length({m.At(0, 1), m.At(1, 1), m.At(2, 1)}),
          sz = Length({m.At(0, 2), m.At(1, 2), m.At(2, 2)});
    if (std::min({sx, sy, sz}) < 1e-8f)
        return {};
    for (int r = 0; r < 3; ++r)
    {
        m.At(r, 0) /= sx;
        m.At(r, 1) /= sy;
        m.At(r, 2) /= sz;
    }
    float trace = m.At(0, 0) + m.At(1, 1) + m.At(2, 2);
    Quat q;
    if (trace > 0)
    {
        float s = std::sqrt(trace + 1) * 2;
        q = {(m.At(2, 1) - m.At(1, 2)) / s, (m.At(0, 2) - m.At(2, 0)) / s,
             (m.At(1, 0) - m.At(0, 1)) / s, s * .25f};
    }
    else
    {
        int i = m.At(1, 1) > m.At(0, 0) ? 1 : 0;
        if (m.At(2, 2) > m.At(i, i))
            i = 2;
        int j = (i + 1) % 3, k = (i + 2) % 3;
        float s = std::sqrt(1 + m.At(i, i) - m.At(j, j) - m.At(k, k)) * 2;
        float v[3]{};
        v[i] = s * .25f;
        v[j] = (m.At(j, i) + m.At(i, j)) / s;
        v[k] = (m.At(k, i) + m.At(i, k)) / s;
        q = {v[0], v[1], v[2], (m.At(k, j) - m.At(j, k)) / s};
    }
    return Normalize(q);
}
} // namespace mmp
