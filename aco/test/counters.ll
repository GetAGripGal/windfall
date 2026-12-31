; SPDX-License-Identifier: MIT
; Some threads count in one place, as Apple's Metal front end emits it (AIR), for counters.sh. In Metal:
;   count: if (o[i] > 5) o[atomic_fetch_add_explicit(&a[3], 1, relaxed)] = i;
;   amounts: the same, but each thread adds its own o[i]
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.2.0"
declare i32 @air.atomic.global.add.u.i32(ptr addrspace(1), i32, i32, i32, i1)
define void @count(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  %v = load i32, ptr addrspace(1) %q, align 4
  %c = icmp ugt i32 %v, 5
  br i1 %c, label %yes, label %no
yes:
  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 3
  %at = call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %p, i32 1, i32 0, i32 2, i1 true)
  %m = zext i32 %at to i64
  %w = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %m
  store i32 %i, ptr addrspace(1) %w, align 4
  br label %no
no:
  ret void
}
define void @amounts(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {
  %n = zext i32 %i to i64
  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  %v = load i32, ptr addrspace(1) %q, align 4
  %c = icmp ugt i32 %v, 5
  br i1 %c, label %yes, label %no
yes:
  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 3
  %at = call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %p, i32 %v, i32 0, i32 2, i1 true)
  %m = zext i32 %at to i64
  %w = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %m
  store i32 %i, ptr addrspace(1) %w, align 4
  br label %no
no:
  ret void
}
!air.kernel = !{!1, !2}
!0 = !{}
!1 = !{ptr @count, !0, !4}
!2 = !{ptr @amounts, !0, !4}
!4 = !{!6, !7, !8}
!6 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"a"}
!7 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!8 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
