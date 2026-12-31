// SPDX-License-Identifier: MIT
// Rays that meet curves and things that move. app_motion.ll is what Apple's compiler makes of it:
//   xcrun metal -std=metal3.1 -O2 -c -emit-llvm app_motion.metal -o app_motion.air && llvm-dis app_motion.air -o app_motion.ll
// with "captures(none)" as nocapture and the lifetime intrinsics with a size, for LLVM 21
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace metal::raytracing;

struct Ray { packed_float3 o; float tmin; packed_float3 d; float tmax; };
struct Settings { uint geometry_cull, opacity, mask, any; };
struct Hit { uint type; float t; uint primitive, geometry, instance, user; packed_float2 bary; uint front; float curve; uint seen; float last; };
struct Seen { uint count; float last; };
struct Says { bool accept [[accept_intersection]]; bool on [[continue_search]]; };
struct SaysWhere { bool accept [[accept_intersection]]; bool on [[continue_search]]; float t [[distance]]; };
static ray make(Ray r) { return ray(float3(r.o), float3(r.d), r.tmin, r.tmax); }

template <typename H> static void give(device Hit &o, H h, Seen s) {
    o.type = uint(h.type);
    o.t = h.distance;
    o.seen = s.count, o.last = s.last;
    if (h.type == intersection_type::none) return;
    o.primitive = h.primitive_id, o.geometry = h.geometry_id, o.instance = h.instance_id, o.user = h.user_instance_id;
    o.bary = h.type == intersection_type::triangle ? h.triangle_barycentric_coord : float2(0);
    o.front = h.type == intersection_type::triangle && h.triangle_front_facing;
    o.curve = h.type == intersection_type::curve ? h.curve_parameter : 0;
}
template <typename X> static void set(thread X &x, constant Settings &s) {
    x.assume_geometry_type(geometry_type::triangle | geometry_type::curve | geometry_type::bounding_box);
    x.set_geometry_cull_mode(geometry_cull_mode(s.geometry_cull));
    x.force_opacity(forced_opacity(s.opacity));
    x.accept_any_intersection(s.any != 0);
}
#define STILL instancing, triangle_data, curve_data, extended_limits
#define MOVING instancing, instance_motion, primitive_motion, triangle_data, curve_data, extended_limits

kernel void curves(instance_acceleration_structure as [[buffer(0)]], device const Ray *rays [[buffer(1)]], device Hit *out [[buffer(2)]],
                   constant Settings &s [[buffer(3)]], intersection_function_table<STILL> table [[buffer(4)]], uint i [[thread_position_in_grid]]) {
    intersector<STILL> x;
    set(x, s);
    Seen seen = {0, 0};
    give(out[i], x.intersect(make(rays[i]), as, s.mask, table, seen), seen);
}
kernel void moving(acceleration_structure<instancing, instance_motion, primitive_motion> as [[buffer(0)]], device const Ray *rays [[buffer(1)]],
                   device Hit *out [[buffer(2)]], constant Settings &s [[buffer(3)]], intersection_function_table<MOVING> table [[buffer(4)]],
                   device const float *times [[buffer(5)]], uint i [[thread_position_in_grid]]) {
    intersector<MOVING> x;
    set(x, s);
    Seen seen = {0, 0};
    give(out[i], x.intersect(make(rays[i]), as, s.mask, times[i], table, seen), seen);
}
// Every other thing that a ray meets counts, by its number and its instance's
[[intersection(triangle, STILL)]] Says still_triangle(uint p [[primitive_id]], uint i [[instance_id]], float t [[distance]], float2 b [[barycentric_coord]],
                                                      ray_data Seen &seen [[payload]]) {
    seen.count++, seen.last = t + b.x;
    return {bool((p + i) & 1), true};
}
[[intersection(curve, STILL)]] Says still_curve(uint p [[primitive_id]], uint i [[instance_id]], float t [[distance]], float u [[curve_parameter]],
                                                float3 o [[origin]], float3 d [[direction]], float nearest [[min_distance]], float farthest [[max_distance]],
                                                ray_data Seen &seen [[payload]]) {
    seen.count++, seen.last = t + u;
    return {bool((p + i) & 1) && t >= nearest && t <= farthest && any(o + d != 0), true};
}
[[intersection(triangle, MOVING)]] Says moving_triangle(uint p [[primitive_id]], uint i [[instance_id]], float t [[distance]], float2 b [[barycentric_coord]],
                                                        ray_data Seen &seen [[payload]]) {
    seen.count++, seen.last = t + b.x;
    return {bool((p + i) & 1), true};
}
[[intersection(curve, MOVING)]] Says moving_curve(uint p [[primitive_id]], uint i [[instance_id]], float t [[distance]], float u [[curve_parameter]],
                                                  float3 o [[origin]], float3 d [[direction]], float when [[time]], ray_data Seen &seen [[payload]]) {
    seen.count++, seen.last = t + u + when + o.x + d.x;
    return {bool((p + i) & 1), true};
}
// in each box a ball that moves along x
[[intersection(bounding_box, MOVING)]] SaysWhere moving_ball(uint p [[primitive_id]], float3 from [[origin]], float3 d [[direction]], float when [[time]],
                                                             float nearest [[min_distance]], float farthest [[max_distance]], ray_data Seen &seen [[payload]],
                                                             device const packed_float4 *balls [[buffer(0)]]) {
    const float4 s = balls[p];
    const float3 o = from - s.xyz - float3(when, 0, 0);
    const float a = dot(d, d), b = dot(o, d), c = dot(o, o) - s.w * s.w, e = b * b - a * c;
    const float t = (-b - sqrt(max(e, 0.0f))) / a;
    const bool hit = e >= 0 && t >= nearest && t < farthest;
    if (hit) seen.count++, seen.last = t;
    return {hit, true, t};
}
