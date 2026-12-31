target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.2.0"
; SPDX-License-Identifier: MIT
%c = type { i32, [4 x i32] }
%s = type { i32, i32, [40 x %c], i32 }
; s x = {}; x.head = i; x.n = 40; for k < 40: x.c[k].a = i + k; x.head and x.tail are used in a loop with x.c[(i + r) % 40].b[r & 3]
define void @split(ptr addrspace(1) %b, i32 %i) {
  %a = alloca %s, align 16
  call void @llvm.memset.p0.i64(ptr align 16 %a, i8 0, i64 812, i1 false)
  store i32 %i, ptr %a, align 16
  %tail = getelementptr inbounds %s, ptr %a, i64 0, i32 3
  store i32 5, ptr %tail, align 4
  br label %fill
fill:
  %k = phi i32 [ 0, %0 ], [ %k1, %fill ]
  %kz = zext i32 %k to i64
  %kp = getelementptr inbounds %s, ptr %a, i64 0, i32 2, i64 %kz, i32 0
  %kv = add i32 %i, %k
  store i32 %kv, ptr %kp, align 4
  %k1 = add i32 %k, 1
  %kd = icmp eq i32 %k1, 40
  br i1 %kd, label %walk, label %fill
walk:
  %r = phi i32 [ 0, %fill ], [ %r1, %walk ]
  %at0 = add i32 %i, %r
  %at = urem i32 %at0, 40
  %atz = zext i32 %at to i64
  %first = getelementptr inbounds i8, ptr %a, i64 8
  %el = getelementptr inbounds %c, ptr %first, i64 %atz
  %r3 = and i32 %r, 3
  %r3z = zext i32 %r3 to i64
  %el1 = getelementptr inbounds %c, ptr %el, i64 0, i32 1, i64 %r3z
  %h = load i32, ptr %a, align 16
  %t = load i32, ptr %tail, align 4
  %x = load i32, ptr %el, align 4
  %y = load i32, ptr %el1, align 4
  %xy = add i32 %x, %y
  %ht = mul i32 %h, %t
  %h1 = xor i32 %ht, %xy
  store i32 %h1, ptr %a, align 16
  store i32 %h1, ptr %el1, align 4
  %r1 = add i32 %r, 1
  %rd = icmp eq i32 %r1, 200
  br i1 %rd, label %done, label %walk
done:
  %v = load i32, ptr %a, align 16
  %iz = zext i32 %i to i64
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %iz
  store i32 %v, ptr addrspace(1) %bp, align 4
  ret void
}
; the same steps in both arrays: an index behind the first can mean the second, so nothing is split between them
%t = type { i32, [40 x i32], i32, [40 x i32] }
define void @whole(ptr addrspace(1) %b, i32 %i) {
  %a = alloca %t, align 16
  call void @llvm.memset.p0.i64(ptr align 16 %a, i8 1, i64 328, i1 false)
  %m = urem i32 %i, 41
  %mz = zext i32 %m to i64
  %last = getelementptr inbounds i8, ptr %a, i64 160
  %p = getelementptr inbounds i32, ptr %last, i64 %mz
  store i32 %i, ptr %p, align 4
  %n = getelementptr inbounds %t, ptr %a, i64 0, i32 2
  %v = load i32, ptr %n, align 4
  %iz = zext i32 %i to i64
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %iz
  store i32 %v, ptr addrspace(1) %bp, align 4
  ret void
}
; x is a %s without its array's place: x.c[..] is reached only if x.n is not 0, which it always is, so that code goes
%u = type { [8 x i8] }
define void @short(ptr addrspace(1) %b, i32 %i) {
  %a = alloca %u, align 16
  store i32 %i, ptr %a, align 16
  %np = getelementptr inbounds %s, ptr %a, i64 0, i32 1
  store i32 0, ptr %np, align 4
  br label %loop
loop:
  %r = phi i32 [ 0, %0 ], [ %r1, %next ]
  %n = load i32, ptr %np, align 4
  %none = icmp eq i32 %n, 0
  br i1 %none, label %next, label %some
some:
  %rz = zext i32 %r to i64
  %e = getelementptr inbounds %s, ptr %a, i64 0, i32 2, i64 %rz, i32 0
  store i32 %r, ptr %e, align 4
  store i32 7, ptr %a, align 16
  br label %next
next:
  %h = load i32, ptr %a, align 16
  %h3 = mul i32 %h, 3
  store i32 %h3, ptr %a, align 16
  %r1 = add i32 %r, 1
  %rd = icmp eq i32 %r1, 9
  br i1 %rd, label %done, label %loop
done:
  %v = load i32, ptr %a, align 16
  %iz = zext i32 %i to i64
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %iz
  store i32 %v, ptr addrspace(1) %bp, align 4
  ret void
}
; x is a whole %s, used through a cast. x.n starts at 0 and only grows where it isn't 0, so again nothing uses x.c
define void @constant(ptr addrspace(1) %b, i32 %i) {
  %a = alloca %s, align 16
  %x = bitcast ptr %a to ptr
  store i32 %i, ptr %x, align 16
  %np = getelementptr inbounds %s, ptr %x, i64 0, i32 1
  store i32 0, ptr %np, align 4
  br label %loop
loop:
  %r = phi i32 [ 0, %0 ], [ %r1, %next ]
  %n = load i32, ptr %np, align 4
  %none = icmp eq i32 %n, 0
  br i1 %none, label %next, label %some
some:
  %n1 = add i32 %n, 1
  store i32 %n1, ptr %np, align 4
  %nz = zext i32 %n to i64
  %e = getelementptr inbounds %s, ptr %x, i64 0, i32 2, i64 %nz
  store i32 %r, ptr %e, align 4
  %rz = zext i32 %r to i64
  %e2 = getelementptr inbounds %s, ptr %x, i64 0, i32 2, i64 %rz
  %same = icmp eq ptr %e, %e2
  %add = zext i1 %same to i32
  store i32 %add, ptr %x, align 16
  br label %next
next:
  %h = load i32, ptr %x, align 16
  %h3 = mul i32 %h, 3
  store i32 %h3, ptr %x, align 16
  %r1 = add i32 %r, 1
  %rd = icmp eq i32 %r1, 9
  br i1 %rd, label %done, label %loop
done:
  %v = load i32, ptr %x, align 16
  %iz = zext i32 %i to i64
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %iz
  store i32 %v, ptr addrspace(1) %bp, align 4
  ret void
}
; x is a whole %s; the loop picks x.head or x.c[at].a, where `at` is far outside of x.c whenever x.head is meant
define void @pick(ptr addrspace(1) %b, i32 %i) {
  %a = alloca %s, align 16
  call void @llvm.memset.p0.i64(ptr align 16 %a, i8 0, i64 812, i1 false)
  store i32 %i, ptr %a, align 16
  br label %loop
loop:
  %r = phi i32 [ 0, %0 ], [ %r1, %loop ]
  %sum = phi i32 [ 0, %0 ], [ %sum1, %loop ]
  %odd = and i32 %r, 1
  %head = icmp eq i32 %odd, 0
  %at0 = add i32 %i, %r
  %at = urem i32 %at0, 39
  %far = select i1 %head, i32 100000000, i32 %at
  %fz = zext i32 %far to i64
  %e = getelementptr inbounds %s, ptr %a, i64 0, i32 2, i64 %fz, i32 0
  %p = select i1 %head, ptr %a, ptr %e
  %v = load i32, ptr %p, align 4
  %sum1 = add i32 %sum, %v
  %rz = zext i32 %at to i64
  %e1 = getelementptr inbounds %s, ptr %a, i64 0, i32 2, i64 %rz, i32 0
  %r1 = add i32 %r, 1
  %e2 = getelementptr inbounds %c, ptr %e1, i64 1
  store i32 %r1, ptr %e2, align 4
  %rd = icmp eq i32 %r1, 200
  br i1 %rd, label %done, label %loop
done:
  %iz = zext i32 %i to i64
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %iz
  store i32 %sum1, ptr addrspace(1) %bp, align 4
  ret void
}
declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)
!air.kernel = !{!1, !5, !6, !7, !8}
!0 = !{}
!1 = !{ptr @split, !0, !2}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!5 = !{ptr @whole, !0, !2}
!6 = !{ptr @short, !0, !2}
!7 = !{ptr @constant, !0, !2}
!8 = !{ptr @pick, !0, !2}
