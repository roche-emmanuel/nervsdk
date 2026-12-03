#ifndef NV_VG_TRANSFORM_H_
#define NV_VG_TRANSFORM_H_

#include <nvk/vg/vg_common.h>

namespace nv::vg {

/** 2D affine transform, using the HTML canvas convention:
 *
 *   | a c e |   x' = a*x + c*y + e
 *   | b d f |   y' = b*x + d*y + f
 *   | 0 0 1 |
 *
 * Composition: (A * B).apply(p) == A.apply(B.apply(p)).
 */
struct Transform {
    F32 a{1.0F};
    F32 b{0.0F};
    F32 c{0.0F};
    F32 d{1.0F};
    F32 e{0.0F};
    F32 f{0.0F};

    constexpr Transform() = default;
    constexpr Transform(F32 aa, F32 bb, F32 cc, F32 dd, F32 ee, F32 ff)
        : a(aa), b(bb), c(cc), d(dd), e(ee), f(ff) {}

    static constexpr auto identity() -> Transform { return {}; }

    static constexpr auto translation(F32 tx, F32 ty) -> Transform {
        return {1.0F, 0.0F, 0.0F, 1.0F, tx, ty};
    }

    static constexpr auto scaling(F32 sx, F32 sy) -> Transform {
        return {sx, 0.0F, 0.0F, sy, 0.0F, 0.0F};
    }

    static constexpr auto scaling(F32 s) -> Transform { return scaling(s, s); }

    /** Rotation by 'angle' radians. With the Y axis pointing down, a
     * positive angle is a clockwise rotation on screen (as in CSS). */
    static auto rotation(F32 angle) -> Transform {
        F32 cs = std::cos(angle);
        F32 sn = std::sin(angle);
        return {cs, sn, -sn, cs, 0.0F, 0.0F};
    }

    /** Rotation around a pivot point. */
    static auto rotation(F32 angle, F32 px, F32 py) -> Transform {
        return translation(px, py) * rotation(angle) *
               translation(-px, -py);
    }

    /** Rotation given in degrees. */
    static auto rotation_deg(F32 degrees) -> Transform {
        return rotation(degrees * (F32)nv::PI / 180.0F);
    }

    /** Composition: (*this) * rhs, ie. rhs is applied first. */
    constexpr auto operator*(const Transform& r) const -> Transform {
        return {a * r.a + c * r.b,     b * r.a + d * r.b,
                a * r.c + c * r.d,     b * r.c + d * r.d,
                a * r.e + c * r.f + e, b * r.e + d * r.f + f};
    }

    auto operator*=(const Transform& r) -> Transform& {
        *this = *this * r;
        return *this;
    }

    constexpr auto operator==(const Transform& r) const -> bool {
        return a == r.a && b == r.b && c == r.c && d == r.d && e == r.e &&
               f == r.f;
    }

    /** Append a translation (applied before the current transform). */
    auto translate(F32 tx, F32 ty) -> Transform& {
        return *this *= translation(tx, ty);
    }

    /** Append a rotation (applied before the current transform). */
    auto rotate(F32 angle) -> Transform& { return *this *= rotation(angle); }

    /** Append a scale (applied before the current transform). */
    auto scale(F32 sx, F32 sy) -> Transform& {
        return *this *= scaling(sx, sy);
    }

    /** Transform a point */
    [[nodiscard]] auto apply(F32 x, F32 y) const -> Vec2f {
        return {a * x + c * y + e, b * x + d * y + f};
    }

    [[nodiscard]] auto apply(const Vec2f& p) const -> Vec2f {
        return apply(p.x(), p.y());
    }

    /** Transform a vector (no translation) */
    [[nodiscard]] auto apply_vector(const Vec2f& v) const -> Vec2f {
        return {a * v.x() + c * v.y(), b * v.x() + d * v.y()};
    }

    [[nodiscard]] constexpr auto determinant() const -> F32 {
        return a * d - b * c;
    }

    /** Inverse transform (identity if not invertible). */
    [[nodiscard]] auto inverse() const -> Transform {
        F32 det = determinant();
        if (std::abs(det) < 1e-12F) {
            return {};
        }
        F32 id = 1.0F / det;
        Transform res{d * id, -b * id, -c * id, a * id, 0.0F, 0.0F};
        res.e = -(res.a * e + res.c * f);
        res.f = -(res.b * e + res.d * f);
        return res;
    }

    [[nodiscard]] constexpr auto is_identity() const -> bool {
        return a == 1.0F && b == 0.0F && c == 0.0F && d == 1.0F && e == 0.0F &&
               f == 0.0F;
    }

    /** True if this transform is only a translation. */
    [[nodiscard]] constexpr auto is_translation() const -> bool {
        return a == 1.0F && b == 0.0F && c == 0.0F && d == 1.0F;
    }

    /** True if this transform keeps axis aligned rectangles axis aligned
     * (translation + scale, no rotation/skew). */
    [[nodiscard]] constexpr auto is_axis_aligned() const -> bool {
        return b == 0.0F && c == 0.0F;
    }

    /** Largest scale factor applied by this transform (largest singular
     * value of the linear part). */
    [[nodiscard]] auto max_scale() const -> F32 {
        // Singular values of [[a c][b d]]:
        F32 s1 = a * a + b * b + c * c + d * d;
        F32 det = determinant();
        F32 disc = std::sqrt(std::max(0.0F, s1 * s1 - 4.0F * det * det));
        return std::sqrt(std::max(0.0F, 0.5F * (s1 + disc)));
    }

    /** Mean scale factor (square root of the absolute determinant) */
    [[nodiscard]] auto mean_scale() const -> F32 {
        return std::sqrt(std::abs(determinant()));
    }

    /** Transform an axis aligned rect and return the bounds of the result. */
    [[nodiscard]] auto apply_bounds(const Rect& r) const -> Rect {
        Rect res = Rect::invalid();
        auto p0 = apply(r.x0, r.y0);
        auto p1 = apply(r.x1, r.y0);
        auto p2 = apply(r.x0, r.y1);
        auto p3 = apply(r.x1, r.y1);
        res.extend(p0.x(), p0.y());
        res.extend(p1.x(), p1.y());
        res.extend(p2.x(), p2.y());
        res.extend(p3.x(), p3.y());
        return res;
    }
};

} // namespace nv::vg

#endif
