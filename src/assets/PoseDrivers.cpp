#include <hksr/framework/assets/PoseDrivers.hpp>
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>;

void Need(bool ok, const char* msg) {
    if (!ok)
        throw std::invalid_argument(msg);
}

bool ValidBonePath(const std::string& p) {
    if (p.empty() || p.front() == '/' || p.back() == '/' || p.find('\\') != p.npos || p.find('\0') != p.npos)
        return false;
    std::size_t at = 0;
    while (at < p.size()) {
        const auto end = p.find('/', at);
        const auto part = p.substr(at, end == p.npos ? end : end - at);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (end == p.npos)
            break;
        at = end + 1;
    }
    return true;
}

template <class T> bool Finite(const T& v) {
    for (float x : v)
        if (!std::isfinite(x))
            return false;
    return true;
}

float NormSq3(const Vec3& v) {
    return v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
}

Vec3 Normalize3(const Vec3& v) {
    const float len = std::sqrt(NormSq3(v));
    if (len < 1e-6f)
        return {1.f, 0.f, 0.f};
    return {v[0] / len, v[1] / len, v[2] / len};
}

float Dot3(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vec3 Cross3(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Quat NormalizeQ(const Quat& q) {
    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len < 1e-6f)
        return {0.f, 0.f, 0.f, 1.f};
    return {q[0] / len, q[1] / len, q[2] / len, q[3] / len};
}

Quat InvQ(const Quat& q) {
    const auto u = NormalizeQ(q);
    return {-u[0], -u[1], -u[2], u[3]};
}

Quat MulQ(const Quat& a, const Quat& b) {
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
    };
}

Vec3 RotateV(const Quat& q_in, const Vec3& v) {
    const auto q = NormalizeQ(q_in);
    const Vec3 u{q[0], q[1], q[2]};
    const Vec3 t_raw = Cross3(u, v);
    const Vec3 t{2.f * t_raw[0], 2.f * t_raw[1], 2.f * t_raw[2]};
    const Vec3 c = Cross3(u, t);
    return {v[0] + q[3] * t[0] + c[0], v[1] + q[3] * t[1] + c[1], v[2] + q[3] * t[2] + c[2]};
}

Quat AxisAngleQ(const Vec3& axis, float radians) {
    const float half = 0.5f * radians;
    const float s = std::sin(half);
    const float c = std::cos(half);
    return NormalizeQ({axis[0] * s, axis[1] * s, axis[2] * s, c});
}
} // namespace

void ValidatePoseDriverInput(const PoseDriverInput& input) {
    std::set<std::string> targets;
    for (const auto& t : input.twist_bones) {
        Need(ValidBonePath(t.target) && targets.insert(t.target).second, "twist bone target path invalid or duplicate");
        Need(ValidBonePath(t.parent) && ValidBonePath(t.source), "twist bone parent/source path invalid");
        Need(Finite(t.axis) && NormSq3(t.axis) > 1e-6f, "twist bone axis invalid");
        Need(std::isfinite(t.ratio) && std::abs(t.ratio) <= 4.f, "twist bone ratio invalid");
        Need(Finite(t.source_rest_rotation) && Finite(t.target_rest_rotation), "twist bone rest rotation nonfinite");
        const float sn = t.source_rest_rotation[0] * t.source_rest_rotation[0] +
                         t.source_rest_rotation[1] * t.source_rest_rotation[1] +
                         t.source_rest_rotation[2] * t.source_rest_rotation[2] +
                         t.source_rest_rotation[3] * t.source_rest_rotation[3];
        const float tn = t.target_rest_rotation[0] * t.target_rest_rotation[0] +
                         t.target_rest_rotation[1] * t.target_rest_rotation[1] +
                         t.target_rest_rotation[2] * t.target_rest_rotation[2] +
                         t.target_rest_rotation[3] * t.target_rest_rotation[3];
        Need(std::abs(sn - 1.f) < 0.01f && std::abs(tn - 1.f) < 0.01f, "twist bone rest rotation not unit");
    }
    for (const auto& f : input.follower_bones) {
        Need(ValidBonePath(f.target) && targets.insert(f.target).second,
             "follower bone target path invalid or duplicate");
        Need(ValidBonePath(f.parent) && ValidBonePath(f.source), "follower bone parent/source path invalid");
        Need(std::isfinite(f.ratio) && std::abs(f.ratio) <= 4.f, "follower bone ratio invalid");
        Need(Finite(f.source_rest_rotation) && Finite(f.target_rest_rotation),
             "follower bone rest rotation nonfinite");
        const float sn = f.source_rest_rotation[0] * f.source_rest_rotation[0] +
                         f.source_rest_rotation[1] * f.source_rest_rotation[1] +
                         f.source_rest_rotation[2] * f.source_rest_rotation[2] +
                         f.source_rest_rotation[3] * f.source_rest_rotation[3];
        const float tn = f.target_rest_rotation[0] * f.target_rest_rotation[0] +
                         f.target_rest_rotation[1] * f.target_rest_rotation[1] +
                         f.target_rest_rotation[2] * f.target_rest_rotation[2] +
                         f.target_rest_rotation[3] * f.target_rest_rotation[3];
        Need(std::abs(sn - 1.f) < 0.01f && std::abs(tn - 1.f) < 0.01f, "follower bone rest rotation not unit");
    }
    std::set<std::string> shapes;
    for (const auto& a : input.angle_blendshapes) {
        Need(!a.shape.empty() && a.shape.find('\0') == a.shape.npos && shapes.insert(a.shape).second,
             "angle blendshape name invalid or duplicate");
        Need(ValidBonePath(a.parent) && ValidBonePath(a.child), "angle blendshape parent/child path invalid");
        Need(Finite(a.rest_direction) && NormSq3(a.rest_direction) > 1e-6f, "angle blendshape rest_direction invalid");
        Need(Finite(a.bend_direction), "angle blendshape bend_direction nonfinite");
        Need(Finite(a.child_rest_rotation), "angle blendshape child_rest_rotation nonfinite");
        const float cn = a.child_rest_rotation[0] * a.child_rest_rotation[0] +
                         a.child_rest_rotation[1] * a.child_rest_rotation[1] +
                         a.child_rest_rotation[2] * a.child_rest_rotation[2] +
                         a.child_rest_rotation[3] * a.child_rest_rotation[3];
        Need(std::abs(cn - 1.f) < 0.01f, "angle blendshape child_rest_rotation not unit");
        Need(std::isfinite(a.start_degrees) && std::isfinite(a.full_degrees) && a.start_degrees >= 0.f &&
                 a.full_degrees > a.start_degrees && a.full_degrees <= 180.f,
             "angle blendshape degree range invalid");
        Need(std::isfinite(a.max_weight) && a.max_weight >= 0.f && a.max_weight <= 200.f,
             "angle blendshape max_weight invalid");
    }
    for (const auto& o : input.damped_oscillators) {
        Need(ValidBonePath(o.target) && targets.insert(o.target).second,
             "damped oscillator target path invalid or duplicate");
        Need(ValidBonePath(o.parent), "damped oscillator parent path invalid");
        Need(Finite(o.rest_axis) && NormSq3(o.rest_axis) > 1e-6f, "damped oscillator rest_axis invalid");
        Need(Finite(o.target_rest_rotation), "damped oscillator target_rest_rotation nonfinite");
        const float tn = o.target_rest_rotation[0] * o.target_rest_rotation[0] +
                         o.target_rest_rotation[1] * o.target_rest_rotation[1] +
                         o.target_rest_rotation[2] * o.target_rest_rotation[2] +
                         o.target_rest_rotation[3] * o.target_rest_rotation[3];
        Need(std::abs(tn - 1.f) < 0.01f, "damped oscillator target_rest_rotation not unit");
        Need(o.setting_id.find('\0') == o.setting_id.npos, "damped oscillator setting_id invalid");
        if (!o.setting_id.empty()) {
            Need(std::isfinite(o.setting_min) && std::isfinite(o.setting_max) && o.setting_max > o.setting_min,
                 "damped oscillator setting range invalid");
        }
        Need(std::isfinite(o.natural_frequency_hz) && o.natural_frequency_hz > 0.f && o.natural_frequency_hz <= 50.f &&
                 std::isfinite(o.natural_frequency_hz_at_max) && o.natural_frequency_hz_at_max > 0.f &&
                 o.natural_frequency_hz_at_max <= 50.f,
             "damped oscillator natural_frequency_hz invalid");
        Need(std::isfinite(o.damping_ratio) && o.damping_ratio >= 0.f && o.damping_ratio <= 5.f &&
                 std::isfinite(o.damping_ratio_at_max) && o.damping_ratio_at_max >= 0.f &&
                 o.damping_ratio_at_max <= 5.f,
             "damped oscillator damping_ratio invalid");
        Need(std::isfinite(o.lever_length) && o.lever_length > 1e-4f && o.lever_length <= 5.f &&
                 std::isfinite(o.lever_length_at_max) && o.lever_length_at_max > 1e-4f && o.lever_length_at_max <= 5.f,
             "damped oscillator lever_length invalid");
        Need(std::isfinite(o.gain) && o.gain >= 0.f && o.gain <= 5.f && std::isfinite(o.gain_at_max) &&
                 o.gain_at_max >= 0.f && o.gain_at_max <= 5.f,
             "damped oscillator gain invalid");
        Need(std::isfinite(o.max_degrees) && o.max_degrees > 0.f && o.max_degrees <= 90.f &&
                 std::isfinite(o.max_degrees_at_max) && o.max_degrees_at_max > 0.f && o.max_degrees_at_max <= 90.f,
             "damped oscillator max_degrees invalid");
        for (const auto& mod : o.modifiers) {
            Need(!mod.setting_id.empty() && mod.setting_id.find('\0') == mod.setting_id.npos,
                 "damped oscillator modifier setting_id invalid");
            Need(std::isfinite(mod.setting_min) && std::isfinite(mod.setting_pivot) && std::isfinite(mod.setting_max) &&
                     mod.setting_min <= mod.setting_pivot && mod.setting_pivot <= mod.setting_max &&
                     mod.setting_max > mod.setting_min,
                 "damped oscillator modifier setting range invalid");
            Need(std::isfinite(mod.frequency_scale_at_min) && mod.frequency_scale_at_min >= 0.05f &&
                     mod.frequency_scale_at_min <= 10.f && std::isfinite(mod.frequency_scale_at_max) &&
                     mod.frequency_scale_at_max >= 0.05f && mod.frequency_scale_at_max <= 10.f,
                 "damped oscillator modifier frequency_scale invalid");
            Need(std::isfinite(mod.damping_scale_at_min) && mod.damping_scale_at_min >= 0.05f &&
                     mod.damping_scale_at_min <= 10.f && std::isfinite(mod.damping_scale_at_max) &&
                     mod.damping_scale_at_max >= 0.05f && mod.damping_scale_at_max <= 10.f,
                 "damped oscillator modifier damping_scale invalid");
            Need(std::isfinite(mod.gain_scale_at_min) && mod.gain_scale_at_min >= 0.f &&
                     mod.gain_scale_at_min <= 10.f && std::isfinite(mod.gain_scale_at_max) &&
                     mod.gain_scale_at_max >= 0.f && mod.gain_scale_at_max <= 10.f,
                 "damped oscillator modifier gain_scale invalid");
            Need(std::isfinite(mod.max_degrees_scale_at_min) && mod.max_degrees_scale_at_min >= 0.05f &&
                     mod.max_degrees_scale_at_min <= 10.f && std::isfinite(mod.max_degrees_scale_at_max) &&
                     mod.max_degrees_scale_at_max >= 0.05f && mod.max_degrees_scale_at_max <= 10.f,
                 "damped oscillator modifier max_degrees_scale invalid");
        }
    }
}

std::array<float, 4> EvaluateTwistBone(const TwistBoneDriver& driver, const api::SpringPose& parent_pose,
                                       const api::SpringPose& source_pose) {
    const Quat q_rel = MulQ(InvQ(parent_pose.rotation), NormalizeQ(source_pose.rotation));
    const Quat q_rest = NormalizeQ(driver.source_rest_rotation);
    const Quat q_delta = driver.mode == TwistBoneMode::FollowChild ? MulQ(q_rel, InvQ(q_rest))
                                                                   : MulQ(InvQ(q_rest), q_rel);
    const Vec3 axis = Normalize3(driver.axis);
    const float proj = q_delta[0] * axis[0] + q_delta[1] * axis[1] + q_delta[2] * axis[2];
    const float w = q_delta[3];
    // Ensure shortest-arc extraction so twist angle lies smoothly in [-pi, pi].
    const float sign = w < 0.f ? -1.f : 1.f;
    const float twist_rad = 2.f * std::atan2(sign * proj, sign * w);
    const Quat q_apply = AxisAngleQ(axis, driver.ratio * twist_rad);
    return NormalizeQ(MulQ(q_apply, NormalizeQ(driver.target_rest_rotation)));
}

std::array<float, 4> EvaluateFollowerBone(const FollowerBoneDriver& driver, const api::SpringPose& parent_pose,
                                          const api::SpringPose& source_pose) {
    const Quat q_rel = MulQ(InvQ(parent_pose.rotation), NormalizeQ(source_pose.rotation));
    const Quat q_rest = NormalizeQ(driver.source_rest_rotation);
    Quat q_delta = NormalizeQ(MulQ(q_rel, InvQ(q_rest)));
    // Shortest-arc hemisphere normalization so angle scaling follows minimal 3D rotation path.
    if (q_delta[3] < 0.f)
        q_delta = {-q_delta[0], -q_delta[1], -q_delta[2], -q_delta[3]};
    const float vec_len = std::sqrt(q_delta[0] * q_delta[0] + q_delta[1] * q_delta[1] + q_delta[2] * q_delta[2]);
    Quat q_apply{0.f, 0.f, 0.f, 1.f};
    if (vec_len > 1e-6f && std::abs(driver.ratio) > 1e-6f) {
        const float angle = 2.f * std::atan2(vec_len, q_delta[3]);
        const Vec3 axis{q_delta[0] / vec_len, q_delta[1] / vec_len, q_delta[2] / vec_len};
        q_apply = AxisAngleQ(axis, driver.ratio * angle);
    }
    return NormalizeQ(MulQ(q_apply, NormalizeQ(driver.target_rest_rotation)));
}

float EvaluateAngleBlendShape(const AngleBlendShapeDriver& driver, const api::SpringPose& parent_pose,
                              const api::SpringPose& child_pose) {
    const Quat q_rel = MulQ(InvQ(parent_pose.rotation), NormalizeQ(child_pose.rotation));
    const Vec3 dir = Normalize3(driver.rest_direction);
    const Vec3 v0 = Normalize3(RotateV(driver.child_rest_rotation, dir));
    const Vec3 v1 = Normalize3(RotateV(q_rel, dir));
    const float cos_angle = std::clamp(Dot3(v0, v1), -1.f, 1.f);
    const float angle_deg = std::acos(cos_angle) * (180.f / 3.14159265358979323846f);
    if (NormSq3(driver.bend_direction) > 1e-6f) {
        const Vec3 bend = Normalize3(driver.bend_direction);
        // Project deflection perpendicular to v0 onto bend_direction.
        const Vec3 perp{v1[0] - cos_angle * v0[0], v1[1] - cos_angle * v0[1], v1[2] - cos_angle * v0[2]};
        if (Dot3(perp, bend) <= 0.f)
            return 0.f;
    }
    if (angle_deg <= driver.start_degrees)
        return 0.f;
    const float t = std::clamp((angle_deg - driver.start_degrees) / (driver.full_degrees - driver.start_degrees), 0.f, 1.f);
    return t * driver.max_weight;
}

std::array<float, 4> EvaluateDampedOscillator(const DampedOscillatorDriver& driver, DampedOscillatorState& state,
                                              const api::SpringPose& parent_pose, const api::SpringPose& target_pose,
                                              float dt_seconds, float setting_value, const float* modifier_values,
                                              std::size_t modifier_count) {
    constexpr float kPi = 3.14159265358979323846f;
    const Quat q_rest = NormalizeQ(driver.target_rest_rotation);
    const Quat q_ref = NormalizeQ(MulQ(NormalizeQ(parent_pose.rotation), q_rest));
    const Vec3 r_local = Normalize3(driver.rest_axis);

    const float t =
        driver.setting_id.empty() || driver.setting_max <= driver.setting_min
            ? 0.f
            : std::clamp((setting_value - driver.setting_min) / (driver.setting_max - driver.setting_min), 0.f, 1.f);
    float fn_hz = driver.natural_frequency_hz *
                  std::pow(driver.natural_frequency_hz_at_max / driver.natural_frequency_hz, t);
    float zeta = driver.damping_ratio + (driver.damping_ratio_at_max - driver.damping_ratio) * t;
    const float lever = driver.lever_length + (driver.lever_length_at_max - driver.lever_length) * t;
    float gain = driver.gain + (driver.gain_at_max - driver.gain) * t;
    float max_deg = driver.max_degrees + (driver.max_degrees_at_max - driver.max_degrees) * t;

    const std::size_t n_mods = (std::min)(driver.modifiers.size(), modifier_count);
    for (std::size_t mi = 0; mi < n_mods && modifier_values; ++mi) {
        const auto& mod = driver.modifiers[mi];
        const float w = std::isfinite(modifier_values[mi]) ? modifier_values[mi] : mod.setting_pivot;
        if (w < mod.setting_pivot && mod.setting_pivot > mod.setting_min) {
            const float u = std::clamp((mod.setting_pivot - w) / (mod.setting_pivot - mod.setting_min), 0.f, 1.f);
            fn_hz *= std::pow(mod.frequency_scale_at_min, u);
            zeta *= std::pow(mod.damping_scale_at_min, u);
            gain *= 1.f + (mod.gain_scale_at_min - 1.f) * u;
            max_deg *= 1.f + (mod.max_degrees_scale_at_min - 1.f) * u;
        } else if (w > mod.setting_pivot && mod.setting_max > mod.setting_pivot) {
            const float u = std::clamp((w - mod.setting_pivot) / (mod.setting_max - mod.setting_pivot), 0.f, 1.f);
            fn_hz *= std::pow(mod.frequency_scale_at_max, u);
            zeta *= std::pow(mod.damping_scale_at_max, u);
            gain *= 1.f + (mod.gain_scale_at_max - 1.f) * u;
            max_deg *= 1.f + (mod.max_degrees_scale_at_max - 1.f) * u;
        }
    }
    fn_hz = std::clamp(fn_hz, 0.2f, 50.f);
    zeta = std::clamp(zeta, 0.02f, 5.f);
    gain = std::clamp(gain, 0.f, 10.f);
    const float max_rad = std::clamp(max_deg, 0.5f, 60.f) * (kPi / 180.f);

    const Vec3 r_world = RotateV(q_ref, r_local);
    const Vec3 rest_world{
        target_pose.position[0] + lever * r_world[0],
        target_pose.position[1] + lever * r_world[1],
        target_pose.position[2] + lever * r_world[2],
    };

    const Vec3 delta_rest{
        rest_world[0] - state.prev_rest_world[0],
        rest_world[1] - state.prev_rest_world[1],
        rest_world[2] - state.prev_rest_world[2],
    };
    const float jump_sq = NormSq3(delta_rest);
    // Reset cleanly on first tick, large frame hitch (>150 ms), or discontinuous teleport (>0.5 m).
    if (!state.initialized || !std::isfinite(dt_seconds) || dt_seconds > 0.15f || jump_sq > 0.25f) {
        state.initialized = true;
        state.prev_rest_world = rest_world;
        state.mass_pos_world = rest_world;
        state.mass_vel_world = {0.f, 0.f, 0.f};
        return q_rest;
    }

    Vec3 u1{
        state.mass_pos_world[0] - rest_world[0],
        state.mass_pos_world[1] - rest_world[1],
        state.mass_pos_world[2] - rest_world[2],
    };
    if (dt_seconds > 1e-5f) {
        const float inv_dt = 1.f / dt_seconds;
        const Vec3 v_p{delta_rest[0] * inv_dt, delta_rest[1] * inv_dt, delta_rest[2] * inv_dt};
        const Vec3 u0{
            state.mass_pos_world[0] - state.prev_rest_world[0],
            state.mass_pos_world[1] - state.prev_rest_world[1],
            state.mass_pos_world[2] - state.prev_rest_world[2],
        };
        const Vec3 v0{
            state.mass_vel_world[0] - v_p[0],
            state.mass_vel_world[1] - v_p[1],
            state.mass_vel_world[2] - v_p[2],
        };

        // Closed-form analytical propagator for u'' + 2*zeta*wn*u' + wn^2*u = 0 under piecewise-constant base velocity.
        const float wn = 2.f * kPi * fn_hz;
        float a_uu = 1.f, a_uv = 0.f, a_vu = 0.f, a_vv = 1.f;
        if (zeta < 0.9999f) {
            const float wd = wn * std::sqrt(1.f - zeta * zeta);
            const float e = std::exp(-zeta * wn * dt_seconds);
            const float c = std::cos(wd * dt_seconds);
            const float s = std::sin(wd * dt_seconds);
            const float k = (zeta * wn) / wd;
            a_uu = e * (c + k * s);
            a_uv = e * (s / wd);
            a_vu = -e * ((wn * wn) / wd) * s;
            a_vv = e * (c - k * s);
        } else if (zeta <= 1.0001f) {
            const float e = std::exp(-wn * dt_seconds);
            a_uu = e * (1.f + wn * dt_seconds);
            a_uv = e * dt_seconds;
            a_vu = -e * wn * wn * dt_seconds;
            a_vv = e * (1.f - wn * dt_seconds);
        } else {
            const float wh = wn * std::sqrt(zeta * zeta - 1.f);
            const float r1 = -zeta * wn + wh;
            const float r2 = -zeta * wn - wh;
            const float e1 = std::exp(r1 * dt_seconds);
            const float e2 = std::exp(r2 * dt_seconds);
            const float inv_diff = 1.f / (r1 - r2);
            a_uu = (r1 * e2 - r2 * e1) * inv_diff;
            a_uv = (e1 - e2) * inv_diff;
            a_vu = r1 * r2 * (e2 - e1) * inv_diff;
            a_vv = (r1 * e1 - r2 * e2) * inv_diff;
        }

        u1 = {a_uu * u0[0] + a_uv * v0[0], a_uu * u0[1] + a_uv * v0[1], a_uu * u0[2] + a_uv * v0[2]};
        const Vec3 v1{a_vu * u0[0] + a_vv * v0[0], a_vu * u0[1] + a_vv * v0[1], a_vu * u0[2] + a_vv * v0[2]};
        const Vec3 next_pos{rest_world[0] + u1[0], rest_world[1] + u1[1], rest_world[2] + u1[2]};
        const Vec3 next_vel{v_p[0] + v1[0], v_p[1] + v1[1], v_p[2] + v1[2]};
        if (!Finite(next_pos) || !Finite(next_vel)) {
            state.prev_rest_world = rest_world;
            state.mass_pos_world = rest_world;
            state.mass_vel_world = {0.f, 0.f, 0.f};
            return q_rest;
        }
        state.prev_rest_world = rest_world;
        state.mass_pos_world = next_pos;
        state.mass_vel_world = next_vel;
    }

    const Vec3 u_local = RotateV(InvQ(q_ref), u1);
    const float along = Dot3(u_local, r_local);
    const Vec3 u_perp{u_local[0] - along * r_local[0], u_local[1] - along * r_local[1],
                      u_local[2] - along * r_local[2]};
    const float perp_len = std::sqrt(NormSq3(u_perp));
    if (perp_len < 1e-7f || gain <= 1e-7f)
        return q_rest;

    const float raw_angle = (gain * perp_len) / lever;
    const float angle = max_rad * std::tanh(raw_angle / max_rad);
    const Vec3 t_hat{u_perp[0] / perp_len, u_perp[1] / perp_len, u_perp[2] / perp_len};
    const Vec3 rot_axis = Cross3(r_local, t_hat);
    if (NormSq3(rot_axis) < 1e-12f)
        return q_rest;
    const Quat q_delta = AxisAngleQ(Normalize3(rot_axis), angle);
    return NormalizeQ(MulQ(q_rest, q_delta));
}
} // namespace hksr::framework
