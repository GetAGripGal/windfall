; SPDX-License-Identifier: MIT
; Kernels that find their buffers' addresses in an argument buffer. Checked by addresses.sh.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v26-apple-macosx15.0.0"

; struct args { device uint *a; constant uint *b; device float4 *v; uint n; }
%args = type { ptr addrspace(1), ptr addrspace(2), ptr addrspace(1), i32 }
%node = type { ptr addrspace(1), i32, i32 }

declare i32 @air.atomic.global.add.u.i32(ptr addrspace(1), i32, i32, i32, i1)
declare float @air.atomic.global.add.f32(ptr addrspace(1), float, i32, i32, i1)
declare i32 @air.atomic.global.cmpxchg.weak.i32(ptr addrspace(1), ptr, i32, i32, i32, i32, i32, i1)
declare void @llvm.memcpy.p1.p1.i64(ptr addrspace(1), ptr addrspace(1), i64, i1)
declare void @llvm.memcpy.p0.p2.i64(ptr, ptr addrspace(2), i64, i1)

; args.a[i - 1] = args.b[i] + 5: only reads slot 0
define void @store(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %pa = getelementptr inbounds %args, ptr addrspace(2) %args, i64 0, i32 0
  %pb = getelementptr inbounds %args, ptr addrspace(2) %args, i64 0, i32 1
  %a = load ptr addrspace(1), ptr addrspace(2) %pa, align 8
  %b = load ptr addrspace(2), ptr addrspace(2) %pb, align 8
  %n = zext i32 %i to i64
  %q = getelementptr inbounds i32, ptr addrspace(2) %b, i64 %n
  %x = load i32, ptr addrspace(2) %q, align 4
  %y = add i32 %x, 5
  %a1 = getelementptr inbounds i32, ptr addrspace(1) %a, i64 -1
  %p = getelementptr inbounds i32, ptr addrspace(1) %a1, i64 %n
  store i32 %y, ptr addrspace(1) %p, align 4
  ret void
}

; o[i] = args.a[i]: stores nothing through an address
define void @read(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %a = load ptr addrspace(1), ptr addrspace(2) %args, align 8
  %n = zext i32 %i to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %n
  %x = load i32, ptr addrspace(1) %p, align 4
  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  store i32 %x, ptr addrspace(1) %q, align 4
  ret void
}

; o[(6434 - i) * 256 + i], as the compiler gets it: only the constant makes the offset positive
define void @falling(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %d = sub i32 6434, %i
  %m = mul i32 %d, 256
  %s = add i32 %m, %i
  %n = zext i32 %s to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  %x = load i32, ptr addrspace(1) %p, align 4
  store i32 %x, ptr addrspace(1) %o, align 4
  ret void
}

; o[(6179 + i) * 256 + i]
define void @rising(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %d = add i32 6179, %i
  %m = mul i32 %d, 256
  %s = add i32 %m, %i
  %n = zext i32 %s to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  %x = load i32, ptr addrspace(1) %p, align 4
  store i32 %x, ptr addrspace(1) %o, align 4
  ret void
}

; float4s: neighbours of one address
define void @vectors(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %pv = getelementptr inbounds %args, ptr addrspace(2) %args, i64 0, i32 2
  %v = load ptr addrspace(1), ptr addrspace(2) %pv, align 8
  %n = zext i32 %i to i64
  %p = getelementptr inbounds <4 x float>, ptr addrspace(1) %v, i64 %n
  %x = load <4 x float>, ptr addrspace(1) %p, align 16
  %p1 = getelementptr inbounds <4 x float>, ptr addrspace(1) %p, i64 1
  %y = load <4 x float>, ptr addrspace(1) %p1, align 16
  %s = fadd <4 x float> %x, %y
  store <4 x float> %s, ptr addrspace(1) %p, align 16
  ret void
}

define void @atomics(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %a = load ptr addrspace(1), ptr addrspace(2) %args, align 8
  %e = alloca i32, align 4
  store i32 7, ptr %e, align 4
  %n = zext i32 %i to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %n
  %x = call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %p, i32 3, i32 0, i32 2, i1 true)
  %p1 = getelementptr inbounds i32, ptr addrspace(1) %p, i64 1
  %y = call float @air.atomic.global.add.f32(ptr addrspace(1) %p1, float 2.0, i32 0, i32 2, i1 true)
  %p2 = getelementptr inbounds i32, ptr addrspace(1) %p, i64 2
  %z = call i32 @air.atomic.global.cmpxchg.weak.i32(ptr addrspace(1) %p2, ptr %e, i32 %x, i32 0, i32 0, i32 2, i32 2, i1 true)
  ret void
}

; a list walked until its next pointer is null: a phi of addresses
define void @list(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
entry:
  %first = load ptr addrspace(1), ptr addrspace(2) %args, align 8
  %none = icmp eq ptr addrspace(1) %first, null
  br i1 %none, label %done, label %loop
loop:
  %at = phi ptr addrspace(1) [ %first, %entry ], [ %next, %loop ]
  %sum = phi i32 [ 0, %entry ], [ %more, %loop ]
  %pv = getelementptr inbounds %node, ptr addrspace(1) %at, i64 0, i32 1
  %v = load i32, ptr addrspace(1) %pv, align 8
  %more = add i32 %sum, %v
  %next = load ptr addrspace(1), ptr addrspace(1) %at, align 8
  %end = icmp eq ptr addrspace(1) %next, null
  br i1 %end, label %done, label %loop
done:
  %r = phi i32 [ 0, %entry ], [ %more, %loop ]
  %n = zext i32 %i to i64
  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  store i32 %r, ptr addrspace(1) %q, align 4
  ret void
}

; an address or the buffer in slot 1, which counts as written then
define void @either(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %a = load ptr addrspace(1), ptr addrspace(2) %args, align 8
  %odd = trunc i32 %i to i1
  %p = select i1 %odd, ptr addrspace(1) %a, ptr addrspace(1) %o
  %n = zext i32 %i to i64
  %q = getelementptr inbounds i32, ptr addrspace(1) %p, i64 %n
  store i32 9, ptr addrspace(1) %q, align 4
  ret void
}

; pointers copied into thread memory and picked there, bytes copied between addresses, a pointer kept in memory
define void @copies(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %t = alloca [4 x ptr addrspace(1)], align 8
  call void @llvm.memcpy.p0.p2.i64(ptr align 8 %t, ptr addrspace(2) align 8 %args, i64 32, i1 false)
  %k = and i32 %i, 3
  %n = zext i32 %k to i64
  %pt = getelementptr inbounds [4 x ptr addrspace(1)], ptr %t, i64 0, i64 %n
  %x = load ptr addrspace(1), ptr %pt, align 8
  %y = load ptr addrspace(1), ptr %t, align 8
  call void @llvm.memcpy.p1.p1.i64(ptr addrspace(1) align 4 %y, ptr addrspace(1) align 4 %x, i64 20, i1 false)
  %z = getelementptr inbounds i32, ptr addrspace(1) %x, i64 3
  store ptr addrspace(1) %z, ptr addrspace(1) %o, align 8
  ret void
}

; an address kept as an integer: *(device uint *)(args.address + 4 * i)
define void @integer(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %a = load i64, ptr addrspace(2) %args, align 8
  %n = zext i32 %i to i64
  %b = shl i64 %n, 2
  %c = add i64 %a, %b
  %p = inttoptr i64 %c to ptr addrspace(1)
  store i32 1, ptr addrspace(1) %p, align 4
  ret void
}

; no address from memory: the kernel's own buffers only
define void @plain(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %x = load i32, ptr addrspace(2) %args, align 4
  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i32 %i
  store i32 %x, ptr addrspace(1) %q, align 4
  ret void
}

; if (i & 1) o[i] = i, through a pointer that is null otherwise; args.a[i] = 5
define void @maybe(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %a = load ptr addrspace(1), ptr addrspace(2) %args, align 8
  %n = zext i32 %i to i64
  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %n
  %b = trunc i32 %i to i1
  %q = select i1 %b, ptr addrspace(1) %o, ptr addrspace(1) null
  %r = getelementptr inbounds i32, ptr addrspace(1) %q, i64 %n
  store i32 %i, ptr addrspace(1) %r, align 4
  store i32 5, ptr addrspace(1) %p, align 4
  ret void
}

; k = args.b[i]; o[i] = k == 3 || k == 7 || k == 12 || k == 40 ? args.a[k] : 1: LLVM makes a switch of the comparisons
define void @cases(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %pb = getelementptr inbounds %args, ptr addrspace(2) %args, i64 0, i32 1
  %a = load ptr addrspace(1), ptr addrspace(2) %args, align 8
  %b = load ptr addrspace(2), ptr addrspace(2) %pb, align 8
  %n = zext i32 %i to i64
  %q = getelementptr inbounds i32, ptr addrspace(2) %b, i64 %n
  %k = load i32, ptr addrspace(2) %q, align 4
  %c3 = icmp eq i32 %k, 3
  br i1 %c3, label %yes, label %not3
not3:
  %c7 = icmp eq i32 %k, 7
  br i1 %c7, label %yes, label %not7
not7:
  %c12 = icmp eq i32 %k, 12
  br i1 %c12, label %yes, label %not12
not12:
  %c40 = icmp eq i32 %k, 40
  br i1 %c40, label %yes, label %end
yes:
  %kn = zext i32 %k to i64
  %pa = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %kn
  %x = load i32, ptr addrspace(1) %pa, align 4
  br label %end
end:
  %y = phi i32 [ 1, %not12 ], [ %x, %yes ]
  %p = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  store i32 %y, ptr addrspace(1) %p, align 4
  ret void
}

; struct part { float w; thread float *extra; } parts[2]; extra points at one of two other thread arrays, or nowhere:
; o[i] = parts[i & 1].extra ? parts[i & 1].extra[i & 3] : 0
%part = type { float, ptr }
define void @extras(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {
  %x = alloca [4 x i32], align 4
  %y = alloca [4 x i32], align 4
  %parts = alloca [2 x %part], align 8
  %b0 = and i32 %i, 1
  %b1 = and i32 %i, 3
  %n = zext i32 %i to i64
  %n0 = zext i32 %b0 to i64
  %n1 = zext i32 %b1 to i64
  %x1 = getelementptr inbounds [4 x i32], ptr %x, i64 0, i64 %n1
  %y1 = getelementptr inbounds [4 x i32], ptr %y, i64 0, i64 %n1
  store i32 7, ptr %x1, align 4
  store i32 9, ptr %y1, align 4
  %e0 = getelementptr inbounds [2 x %part], ptr %parts, i64 0, i64 0, i32 1
  %e1 = getelementptr inbounds [2 x %part], ptr %parts, i64 0, i64 1, i32 1
  %big = icmp ugt i32 %i, 100
  %some = select i1 %big, ptr null, ptr %y
  store ptr %x, ptr %e0, align 8
  store ptr %some, ptr %e1, align 8
  %e = getelementptr inbounds [2 x %part], ptr %parts, i64 0, i64 %n0, i32 1
  %extra = load ptr, ptr %e, align 8
  %none = icmp eq ptr %extra, null
  br i1 %none, label %end, label %yes
yes:
  %q = getelementptr inbounds i32, ptr %extra, i64 %n1
  %v = load i32, ptr %q, align 4
  br label %end
end:
  %r = phi i32 [ 0, %0 ], [ %v, %yes ]
  %p = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n
  store i32 %r, ptr addrspace(1) %p, align 4
  ret void
}

!air.kernel = !{!0, !1, !2, !3, !4, !5, !6, !7, !8, !15, !16, !17, !18, !19}
!15 = !{ptr @maybe, !10, !11}
!0 = !{ptr @store, !10, !11}
!1 = !{ptr @read, !10, !11}
!2 = !{ptr @vectors, !10, !11}
!3 = !{ptr @atomics, !10, !11}
!4 = !{ptr @list, !10, !11}
!5 = !{ptr @either, !10, !11}
!6 = !{ptr @copies, !10, !11}
!7 = !{ptr @integer, !10, !11}
!8 = !{ptr @plain, !10, !11}
!10 = !{}
!11 = !{!12, !13, !14}
!12 = !{i32 0, !"air.indirect_buffer", !"air.buffer_size", i32 32, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 32, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"args", !"air.arg_name", !"args"}
!13 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!14 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!16 = !{ptr @cases, !10, !11}
!17 = !{ptr @extras, !10, !11}
!18 = !{ptr @falling, !10, !11}
!19 = !{ptr @rising, !10, !11}
