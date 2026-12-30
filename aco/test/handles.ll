; SPDX-License-Identifier: MIT
; Kernels that find textures in memory (argument buffers) and pick samplers from a constant list, as Blender's Cycles does.
; Checked by handles.sh.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v26-apple-macosx15.0.0"

%tex = type { ptr addrspace(1) }
%smp = type { ptr addrspace(2) }
%list = type { [2 x %smp] }
; struct ancillaries { device tex2d_params *textures_2d; device tex3d_params *textures_3d; }
%anc = type { ptr addrspace(1), ptr addrspace(1) }

; linear and nearest, clamp to edge; bicubic
@__air_sampler_state = internal addrspace(2) constant i64 34901797600496201, align 8
@__air_sampler_state.1 = internal addrspace(2) constant i64 34901797600493641, align 8
@samplers = internal unnamed_addr addrspace(2) constant %list { [2 x %smp] [%smp { ptr addrspace(2) @__air_sampler_state }, %smp { ptr addrspace(2) @__air_sampler_state.1 }] }, align 8
@__air_sampler_state.2 = internal addrspace(2) constant i64 34901797600496713, align 8

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)
declare { <4 x float>, i8 } @air.sample_texture_3d.v4f32(ptr addrspace(1), ptr addrspace(2), <3 x float>, i1, <3 x i32>, i1, float, float, i32)
declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
declare { <4 x float>, i8 } @air.read_texture_cube.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, i32, i32, i32)
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)
declare i32 @air.get_width_texture_2d(ptr addrspace(1), i32)
declare i32 @air.get_num_mip_levels_texture_2d(ptr addrspace(1))
declare i1 @air.is_null_texture_2d(ptr addrspace(1))
declare ptr addrspace(2) @air.get_read_sampler()

; o[i] = a.textures_2d[o[i].x].tex.sample(samplers[o[i].y], float2(0.25)): each thread its own texture and sampler
define void @pick(ptr addrspace(2) %a, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %p = getelementptr inbounds <4 x i32>, ptr addrspace(1) %o, i64 %n
  %w = load <4 x i32>, ptr addrspace(1) %p, align 16
  %x = extractelement <4 x i32> %w, i64 0
  %y = extractelement <4 x i32> %w, i64 1
  %tid = zext i32 %x to i64
  %sid = zext i32 %y to i64
  %list = load ptr addrspace(1), ptr addrspace(2) %a, align 8
  %pt = getelementptr inbounds %tex, ptr addrspace(1) %list, i64 %tid, i32 0
  %t = load ptr addrspace(1), ptr addrspace(1) %pt, align 8
  %ps = getelementptr inbounds %list, ptr addrspace(2) @samplers, i64 0, i32 0, i64 %sid, i32 0
  %s = load ptr addrspace(2), ptr addrspace(2) %ps, align 8
  %r = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> <float 0.25, float 0.25>, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  store <4 x float> %v, ptr addrspace(1) %p, align 16
  ret void
}

; o[i] = a.textures_3d[i].tex.sample(a constexpr sampler, float3(0.25))
define void @solid(ptr addrspace(2) %a, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %pl = getelementptr inbounds %anc, ptr addrspace(2) %a, i64 0, i32 1
  %list = load ptr addrspace(1), ptr addrspace(2) %pl, align 8
  %pt = getelementptr inbounds %tex, ptr addrspace(1) %list, i64 %n, i32 0
  %t = load ptr addrspace(1), ptr addrspace(1) %pt, align 8
  %r = call { <4 x float>, i8 } @air.sample_texture_3d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state, <3 x float> <float 0.25, float 0.25, float 0.25>, i1 true, <3 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  %p = getelementptr inbounds <4 x float>, ptr addrspace(1) %o, i64 %n
  store <4 x float> %v, ptr addrspace(1) %p, align 16
  ret void
}

; o[i] = t.sample(samplers[i & 1], float2(0.25)), t a texture argument
define void @listed(ptr addrspace(1) %t, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %k = and i64 %n, 1
  %ps = getelementptr inbounds %list, ptr addrspace(2) @samplers, i64 0, i32 0, i64 %k, i32 0
  %s = load ptr addrspace(2), ptr addrspace(2) %ps, align 8
  %r = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> <float 0.25, float 0.25>, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  %p = getelementptr inbounds <4 x float>, ptr addrspace(1) %o, i64 %n
  store <4 x float> %v, ptr addrspace(1) %p, align 16
  ret void
}

; t = a.textures_2d[i].tex; o[i] = is_null_texture(t) ? 0 : t.read(uint2(i, 1)) + t.get_width() + t.get_num_mip_levels()
define void @ask(ptr addrspace(2) %a, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %list = load ptr addrspace(1), ptr addrspace(2) %a, align 8
  %pt = getelementptr inbounds %tex, ptr addrspace(1) %list, i64 %n, i32 0
  %t = load ptr addrspace(1), ptr addrspace(1) %pt, align 8
  %none = call i1 @air.is_null_texture_2d(ptr addrspace(1) %t)
  br i1 %none, label %end, label %some
some:
  %rs = call ptr addrspace(2) @air.get_read_sampler()
  %c = insertelement <2 x i32> <i32 0, i32 1>, i32 %i, i64 0
  %r = call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %rs, <2 x i32> %c, <2 x i32> zeroinitializer, i32 0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  %x = extractelement <4 x float> %v, i64 0
  %w = call i32 @air.get_width_texture_2d(ptr addrspace(1) %t, i32 0)
  %l = call i32 @air.get_num_mip_levels_texture_2d(ptr addrspace(1) %t)
  %wl = add i32 %w, %l
  %f = uitofp i32 %wl to float
  %y = fadd float %x, %f
  br label %end
end:
  %z = phi float [ 0.0, %0 ], [ %y, %some ]
  %p = getelementptr inbounds float, ptr addrspace(1) %o, i64 %n
  store float %z, ptr addrspace(1) %p, align 4
  ret void
}

; refused: a.textures_2d[0].tex.write(0, uint2(i))
define void @write(ptr addrspace(2) %a, ptr addrspace(1) %o, i32 %i) {
  %list = load ptr addrspace(1), ptr addrspace(2) %a, align 8
  %t = load ptr addrspace(1), ptr addrspace(1) %list, align 8
  %c = insertelement <2 x i32> zeroinitializer, i32 %i, i64 0
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %t, <2 x i32> %c, <4 x float> zeroinitializer, i32 0, i32 2)
  ret void
}

; refused: a cube texture's texel
define void @cube(ptr addrspace(2) %a, ptr addrspace(1) %o, i32 %i) {
  %list = load ptr addrspace(1), ptr addrspace(2) %a, align 8
  %t = load ptr addrspace(1), ptr addrspace(1) %list, align 8
  %rs = call ptr addrspace(2) @air.get_read_sampler()
  %r = call { <4 x float>, i8 } @air.read_texture_cube.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %rs, <2 x i32> zeroinitializer, i32 0, i32 0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  store <4 x float> %v, ptr addrspace(1) %o, align 16
  ret void
}

; refused: a texture from memory with filter::bicubic
define void @bicubic(ptr addrspace(2) %a, ptr addrspace(1) %o, i32 %i) {
  %list = load ptr addrspace(1), ptr addrspace(2) %a, align 8
  %t = load ptr addrspace(1), ptr addrspace(1) %list, align 8
  %r = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state.2, <2 x float> <float 0.25, float 0.25>, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  store <4 x float> %v, ptr addrspace(1) %o, align 16
  ret void
}

!air.kernel = !{!0, !1, !2, !3, !4, !5, !6}
!0 = !{ptr @pick, !10, !11}
!1 = !{ptr @solid, !10, !11}
!2 = !{ptr @listed, !10, !12}
!3 = !{ptr @ask, !10, !11}
!4 = !{ptr @write, !10, !11}
!5 = !{ptr @cube, !10, !11}
!6 = !{ptr @bicubic, !10, !11}
!10 = !{}
!11 = !{!13, !14, !15}
!12 = !{!16, !14, !15}
!13 = !{i32 0, !"air.indirect_buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"ancillaries", !"air.arg_name", !"a"}
!14 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"o"}
!15 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!16 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
