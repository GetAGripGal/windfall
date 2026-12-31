target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.2.0"
; SPDX-License-Identifier: MIT
; struct { uint w[20]; } a[64]; all of a[k] = (i + 3 * k) * (1..20); b[i] = a hash of ten words of a[i % 64]
define void @records(ptr addrspace(1) %b, i32 %i) {
  %a = alloca [1280 x i32], align 4
  br label %fill
fill:
  %k = phi i32 [ 0, %0 ], [ %k1, %fill ]
  %base = mul i32 %k, 20
  %k3 = mul i32 %k, 3
  %kv0 = add i32 %i, %k3
  %o0 = add i32 %base, 0
  %z0 = zext i32 %o0 to i64
  %p0 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z0
  %v0 = mul i32 %kv0, 1
  store i32 %v0, ptr %p0, align 4
  %o1 = add i32 %base, 1
  %z1 = zext i32 %o1 to i64
  %p1 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z1
  %v1 = mul i32 %kv0, 2
  store i32 %v1, ptr %p1, align 4
  %o2 = add i32 %base, 2
  %z2 = zext i32 %o2 to i64
  %p2 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z2
  %v2 = mul i32 %kv0, 3
  store i32 %v2, ptr %p2, align 4
  %o3 = add i32 %base, 3
  %z3 = zext i32 %o3 to i64
  %p3 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z3
  %v3 = mul i32 %kv0, 4
  store i32 %v3, ptr %p3, align 4
  %o4 = add i32 %base, 4
  %z4 = zext i32 %o4 to i64
  %p4 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z4
  %v4 = mul i32 %kv0, 5
  store i32 %v4, ptr %p4, align 4
  %o5 = add i32 %base, 5
  %z5 = zext i32 %o5 to i64
  %p5 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z5
  %v5 = mul i32 %kv0, 6
  store i32 %v5, ptr %p5, align 4
  %o6 = add i32 %base, 6
  %z6 = zext i32 %o6 to i64
  %p6 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z6
  %v6 = mul i32 %kv0, 7
  store i32 %v6, ptr %p6, align 4
  %o7 = add i32 %base, 7
  %z7 = zext i32 %o7 to i64
  %p7 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z7
  %v7 = mul i32 %kv0, 8
  store i32 %v7, ptr %p7, align 4
  %o8 = add i32 %base, 8
  %z8 = zext i32 %o8 to i64
  %p8 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z8
  %v8 = mul i32 %kv0, 9
  store i32 %v8, ptr %p8, align 4
  %o9 = add i32 %base, 9
  %z9 = zext i32 %o9 to i64
  %p9 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z9
  %v9 = mul i32 %kv0, 10
  store i32 %v9, ptr %p9, align 4
  %o10 = add i32 %base, 10
  %z10 = zext i32 %o10 to i64
  %p10 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z10
  %v10 = mul i32 %kv0, 11
  store i32 %v10, ptr %p10, align 4
  %o11 = add i32 %base, 11
  %z11 = zext i32 %o11 to i64
  %p11 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z11
  %v11 = mul i32 %kv0, 12
  store i32 %v11, ptr %p11, align 4
  %o12 = add i32 %base, 12
  %z12 = zext i32 %o12 to i64
  %p12 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z12
  %v12 = mul i32 %kv0, 13
  store i32 %v12, ptr %p12, align 4
  %o13 = add i32 %base, 13
  %z13 = zext i32 %o13 to i64
  %p13 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z13
  %v13 = mul i32 %kv0, 14
  store i32 %v13, ptr %p13, align 4
  %o14 = add i32 %base, 14
  %z14 = zext i32 %o14 to i64
  %p14 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z14
  %v14 = mul i32 %kv0, 15
  store i32 %v14, ptr %p14, align 4
  %o15 = add i32 %base, 15
  %z15 = zext i32 %o15 to i64
  %p15 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z15
  %v15 = mul i32 %kv0, 16
  store i32 %v15, ptr %p15, align 4
  %o16 = add i32 %base, 16
  %z16 = zext i32 %o16 to i64
  %p16 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z16
  %v16 = mul i32 %kv0, 17
  store i32 %v16, ptr %p16, align 4
  %o17 = add i32 %base, 17
  %z17 = zext i32 %o17 to i64
  %p17 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z17
  %v17 = mul i32 %kv0, 18
  store i32 %v17, ptr %p17, align 4
  %o18 = add i32 %base, 18
  %z18 = zext i32 %o18 to i64
  %p18 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z18
  %v18 = mul i32 %kv0, 19
  store i32 %v18, ptr %p18, align 4
  %o19 = add i32 %base, 19
  %z19 = zext i32 %o19 to i64
  %p19 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %z19
  %v19 = mul i32 %kv0, 20
  store i32 %v19, ptr %p19, align 4
  %k1 = add i32 %k, 1
  %kd = icmp eq i32 %k1, 64
  br i1 %kd, label %read, label %fill
read:
  %s = and i32 %i, 63
  %rb = mul i32 %s, 20
  %ro0 = add i32 %rb, 4
  %rz0 = zext i32 %ro0 to i64
  %rp0 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz0
  %rv0 = load i32, ptr %rp0, align 4
  %m0 = mul i32 0, 31
  %x0 = xor i32 %m0, %rv0
  %ro1 = add i32 %rb, 5
  %rz1 = zext i32 %ro1 to i64
  %rp1 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz1
  %rv1 = load i32, ptr %rp1, align 4
  %m1 = mul i32 %x0, 31
  %x1 = xor i32 %m1, %rv1
  %ro2 = add i32 %rb, 6
  %rz2 = zext i32 %ro2 to i64
  %rp2 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz2
  %rv2 = load i32, ptr %rp2, align 4
  %m2 = mul i32 %x1, 31
  %x2 = xor i32 %m2, %rv2
  %ro3 = add i32 %rb, 7
  %rz3 = zext i32 %ro3 to i64
  %rp3 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz3
  %rv3 = load i32, ptr %rp3, align 4
  %m3 = mul i32 %x2, 31
  %x3 = xor i32 %m3, %rv3
  %ro4 = add i32 %rb, 9
  %rz4 = zext i32 %ro4 to i64
  %rp4 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz4
  %rv4 = load i32, ptr %rp4, align 4
  %m4 = mul i32 %x3, 31
  %x4 = xor i32 %m4, %rv4
  %ro5 = add i32 %rb, 10
  %rz5 = zext i32 %ro5 to i64
  %rp5 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz5
  %rv5 = load i32, ptr %rp5, align 4
  %m5 = mul i32 %x4, 31
  %x5 = xor i32 %m5, %rv5
  %ro6 = add i32 %rb, 14
  %rz6 = zext i32 %ro6 to i64
  %rp6 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz6
  %rv6 = load i32, ptr %rp6, align 4
  %m6 = mul i32 %x5, 31
  %x6 = xor i32 %m6, %rv6
  %ro7 = add i32 %rb, 15
  %rz7 = zext i32 %ro7 to i64
  %rp7 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz7
  %rv7 = load i32, ptr %rp7, align 4
  %m7 = mul i32 %x6, 31
  %x7 = xor i32 %m7, %rv7
  %ro8 = add i32 %rb, 16
  %rz8 = zext i32 %ro8 to i64
  %rp8 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz8
  %rv8 = load i32, ptr %rp8, align 4
  %m8 = mul i32 %x7, 31
  %x8 = xor i32 %m8, %rv8
  %ro9 = add i32 %rb, 17
  %rz9 = zext i32 %ro9 to i64
  %rp9 = getelementptr inbounds [1280 x i32], ptr %a, i64 0, i64 %rz9
  %rv9 = load i32, ptr %rp9, align 4
  %m9 = mul i32 %x8, 31
  %x9 = xor i32 %m9, %rv9
  %iz = zext i32 %i to i64
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %iz
  store i32 %x9, ptr addrspace(1) %bp, align 4
  ret void
}
!air.kernel = !{!1}
!0 = !{}
!1 = !{ptr @records, !0, !2}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
