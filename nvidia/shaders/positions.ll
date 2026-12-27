; SPDX-License-Identifier: MIT
; A Metal kernel as Apple's front end emits it (AIR), for the test of shared channels (shared_test.cpp). In Metal:
;   kernel void positions(device uint4x2 *out, threadgroup uint *t, uint3 gid [[thread_position_in_grid]],
;                         uint3 group [[threadgroup_position_in_grid]], uint index [[thread_index_in_threadgroup]],
;                         uint3 n [[threads_per_grid]], uint3 groups [[threadgroups_per_grid]]) {
;       t[index] = pack(gid);  threadgroup_barrier(mem_flags::mem_threadgroup);
;       out[(gid.z * n.y + gid.y) * n.x + gid.x] = { pack(gid), pack(group), t[0], pack(groups), simd_sum(1), the rest unchanged }
;   }                                                               pack(v) = v.x | v.y << 12 | v.z << 22
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.2.0"

declare void @air.wg.barrier(i32, i32)
declare i32 @air.simd_sum.u.i32(i32)

define internal i32 @pack(<3 x i32> %v) alwaysinline {
  %x = extractelement <3 x i32> %v, i32 0
  %y = extractelement <3 x i32> %v, i32 1
  %z = extractelement <3 x i32> %v, i32 2
  %ys = shl i32 %y, 12
  %zs = shl i32 %z, 22
  %a = or i32 %x, %ys
  %b = or i32 %a, %zs
  ret i32 %b
}

define void @positions(ptr addrspace(1) %out, ptr addrspace(3) %t, <3 x i32> %gid, <3 x i32> %group, i32 %index, <3 x i32> %n, <3 x i32> %groups) {
  %me = call i32 @pack(<3 x i32> %gid)
  %mine = getelementptr inbounds i32, ptr addrspace(3) %t, i32 %index
  store i32 %me, ptr addrspace(3) %mine, align 4
  call void @air.wg.barrier(i32 2, i32 1)
  %first = load i32, ptr addrspace(3) %t, align 4
  %lanes = call i32 @air.simd_sum.u.i32(i32 1)
  %g = call i32 @pack(<3 x i32> %group)
  %gs = call i32 @pack(<3 x i32> %groups)
  %x = extractelement <3 x i32> %gid, i32 0
  %y = extractelement <3 x i32> %gid, i32 1
  %z = extractelement <3 x i32> %gid, i32 2
  %nx = extractelement <3 x i32> %n, i32 0
  %ny = extractelement <3 x i32> %n, i32 1
  %zy = mul i32 %z, %ny
  %row = add i32 %zy, %y
  %before = mul i32 %row, %nx
  %at = add i32 %before, %x
  %at8 = mul i32 %at, 8
  %i = zext i32 %at8 to i64
  %p0 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %i
  %p1 = getelementptr inbounds i32, ptr addrspace(1) %p0, i64 1
  %p2 = getelementptr inbounds i32, ptr addrspace(1) %p0, i64 2
  %p3 = getelementptr inbounds i32, ptr addrspace(1) %p0, i64 3
  %p4 = getelementptr inbounds i32, ptr addrspace(1) %p0, i64 4
  store i32 %me, ptr addrspace(1) %p0, align 4
  store i32 %g, ptr addrspace(1) %p1, align 4
  store i32 %first, ptr addrspace(1) %p2, align 4
  store i32 %gs, ptr addrspace(1) %p3, align 4
  store i32 %lanes, ptr addrspace(1) %p4, align 4
  ret void
}

!air.kernel = !{!1}
!0 = !{}
!1 = !{ptr @positions, !0, !2}
!2 = !{!3, !4, !5, !6, !7, !8, !9}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 3, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"t"}
!5 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"gid"}
!6 = !{i32 3, !"air.threadgroup_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"group"}
!7 = !{i32 4, !"air.thread_index_in_threadgroup", !"air.arg_type_name", !"uint", !"air.arg_name", !"index"}
!8 = !{i32 5, !"air.threads_per_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"n"}
!9 = !{i32 6, !"air.threadgroups_per_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"groups"}
