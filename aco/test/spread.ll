; Nvidia: can the warps of a threadgroup run on different processors? (paco_nak.c, spread_warps; spread.sh reads the answer)
source_filename = "spread"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.2.0"

define void @apart(ptr addrspace(1) %b, <3 x i32> %at, <3 x i32> %l) {
  %x = extractelement <3 x i32> %at, i64 0
  %y = extractelement <3 x i32> %l, i64 1
  %i = zext i32 %x to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %i
  store i32 %y, ptr addrspace(1) %p, align 4
  ret void
}

define void @waits(ptr addrspace(1) %b, <3 x i32> %at, <3 x i32> %l) {
  %x = extractelement <3 x i32> %at, i64 0
  %y = extractelement <3 x i32> %l, i64 1
  %i = zext i32 %x to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %i
  store i32 %y, ptr addrspace(1) %p, align 4
  call void @air.wg.barrier(i32 1, i32 1)
  %o = load i32, ptr addrspace(1) %b, align 4
  store i32 %o, ptr addrspace(1) %p, align 4
  ret void
}

define void @lanes(ptr addrspace(1) %b, <3 x i32> %at, <3 x i32> %l) {
  %x = extractelement <3 x i32> %at, i64 0
  %y = extractelement <3 x i32> %l, i64 1
  %i = zext i32 %x to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %i
  %s = call i32 @air.simd_sum.u.i32(i32 %y)
  store i32 %s, ptr addrspace(1) %p, align 4
  ret void
}

declare i32 @air.simd_sum.u.i32(i32)
declare void @air.wg.barrier(i32, i32)

!air.kernel = !{!1, !5, !7}
!7 = !{ptr @lanes, !0, !2}
!0 = !{}
!1 = !{ptr @apart, !0, !2}
!2 = !{!3, !4, !6}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"at"}
!5 = !{ptr @waits, !0, !2}
!6 = !{i32 2, !"air.thread_position_in_threadgroup", !"air.arg_type_name", !"uint3", !"air.arg_name", !"l"}
