target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.2.0"
; SPDX-License-Identifier: MIT
; A matrix of 4x4 times 4 vectors, for reuse.sh: each value is a factor of four products
define void @matrix(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %pm = getelementptr inbounds <4 x float>, ptr addrspace(1) %a, i64 %n
  %m0 = load <4 x float>, ptr addrspace(1) %pm, align 16
  %p1 = getelementptr inbounds <4 x float>, ptr addrspace(1) %pm, i64 1
  %m1 = load <4 x float>, ptr addrspace(1) %p1, align 16
  %p2 = getelementptr inbounds <4 x float>, ptr addrspace(1) %pm, i64 2
  %m2 = load <4 x float>, ptr addrspace(1) %p2, align 16
  %po = getelementptr inbounds <4 x float>, ptr addrspace(1) %o, i64 %n
  %v = load <4 x float>, ptr addrspace(1) %po, align 16
  %x = shufflevector <4 x float> %v, <4 x float> undef, <4 x i32> zeroinitializer
  %y = shufflevector <4 x float> %v, <4 x float> undef, <4 x i32> <i32 1, i32 1, i32 1, i32 1>
  %z = shufflevector <4 x float> %v, <4 x float> undef, <4 x i32> <i32 2, i32 2, i32 2, i32 2>
  %r0 = fmul fast <4 x float> %m0, %x
  %q1 = fmul fast <4 x float> %m1, %y
  %r1 = fadd fast <4 x float> %r0, %q1
  %q2 = fmul fast <4 x float> %m2, %z
  %r2 = fadd fast <4 x float> %r1, %q2
  store <4 x float> %r2, ptr addrspace(1) %po, align 16
  ret void
}
!air.kernel = !{!1}
!0 = !{}
!1 = !{ptr @matrix, !0, !4}
!4 = !{!6, !7, !8}
!6 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"a"}
!7 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"o"}
!8 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
