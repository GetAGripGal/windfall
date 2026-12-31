// SPDX-License-Identifier: MIT
// One ray in one thread: one_ray.m
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace metal::raytracing;
struct one { packed_float3 o; float tmin; packed_float3 d; float tmax; };
struct met { uint type, primitive, front; float t, u, v; uint ran; };
kernel void one_ray(device met *to [[buffer(0)]], constant one &r [[buffer(1)]], primitive_acceleration_structure as [[buffer(2)]]) {
    intersector<triangle_data> i;
    i.assume_geometry_type(geometry_type::triangle);
    i.force_opacity(forced_opacity::opaque);
    const auto h = i.intersect(ray(float3(r.o), float3(r.d), r.tmin, r.tmax), as);
    const bool yes = h.type == intersection_type::triangle;
    to->type = uint(h.type);
    to->primitive = yes ? h.primitive_id : 0;
    to->front = yes ? h.triangle_front_facing : 0;
    to->t = h.distance;
    to->u = yes ? h.triangle_barycentric_coord.x : 0;
    to->v = yes ? h.triangle_barycentric_coord.y : 0;
    to->ran = 0x600dcafe;
}
