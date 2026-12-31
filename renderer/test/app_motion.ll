; SPDX-License-Identifier: MIT
; What Apple's compiler makes of app_motion.metal, with the pointers untyped as LLVM 17 and later write them (llvm-dis)
source_filename = "app_motion.metal"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.0.0"

%struct.Settings = type { i32, i32, i32, i32 }
%struct.Ray = type { [3 x float], float, [3 x float], float }
%struct.Seen = type { i32, float }
%struct.Hit = type { i32, float, i32, i32, i32, i32, [2 x float], i32, float, i32, float }

; Function Attrs: mustprogress nounwind willreturn
define void @curves(ptr addrspace(1) %0, ptr addrspace(1) noundef readonly nocapture "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly nocapture "air-buffer-no-alias" %2, ptr addrspace(2) noundef readonly align 4 nocapture dereferenceable(16) "air-buffer-no-alias" %3, ptr addrspace(1) %4, i32 noundef %5) local_unnamed_addr #0 {
  %7 = alloca i64, align 8
  %8 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 0
  %9 = load i32, ptr addrspace(2) %8, align 4, !tbaa !69, !alias.scope !74, !noalias !77
  %10 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 1
  %11 = load i32, ptr addrspace(2) %10, align 4, !tbaa !82, !alias.scope !74, !noalias !77
  %12 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 3
  %13 = load i32, ptr addrspace(2) %12, align 4, !tbaa !83, !alias.scope !74, !noalias !77
  %14 = icmp ne i32 %13, 0
  %15 = bitcast ptr %7 to ptr
  call void @llvm.lifetime.start.p0(i64 -1, ptr %7)
  store i64 0, ptr %7, align 8
  %16 = zext i32 %5 to i64
  %17 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 0, i64 0
  %18 = load float, ptr addrspace(1) %17, align 4, !tbaa.struct !84, !alias.scope !88, !noalias !89
  %19 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 0, i64 1
  %20 = load float, ptr addrspace(1) %19, align 4, !tbaa.struct !90, !alias.scope !88, !noalias !89
  %21 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 0, i64 2
  %22 = load float, ptr addrspace(1) %21, align 4, !tbaa.struct !91, !alias.scope !88, !noalias !89
  %23 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 1
  %24 = load float, ptr addrspace(1) %23, align 4, !tbaa.struct !92, !alias.scope !88, !noalias !89
  %25 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 2, i64 0
  %26 = load float, ptr addrspace(1) %25, align 4, !tbaa.struct !93, !alias.scope !88, !noalias !89
  %27 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 2, i64 1
  %28 = load float, ptr addrspace(1) %27, align 4, !tbaa.struct !94, !alias.scope !88, !noalias !89
  %29 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 2, i64 2
  %30 = load float, ptr addrspace(1) %29, align 4, !tbaa.struct !95, !alias.scope !88, !noalias !89
  %31 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %16, i32 3
  %32 = load float, ptr addrspace(1) %31, align 4, !tbaa.struct !96, !alias.scope !88, !noalias !89
  %33 = insertelement <3 x float> undef, float %18, i64 0
  %34 = insertelement <3 x float> %33, float %20, i64 1
  %35 = insertelement <3 x float> %34, float %22, i64 2
  %36 = insertelement <3 x float> undef, float %26, i64 0
  %37 = insertelement <3 x float> %36, float %28, i64 1
  %38 = insertelement <3 x float> %37, float %30, i64 2
  %39 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 2
  %40 = load i32, ptr addrspace(2) %39, align 4, !tbaa !97, !alias.scope !74, !noalias !77
  %41 = call { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } @air.intersect.instancing.triangle_data.curve_data.extended_limits(<3 x float> %35, <3 x float> %38, float %24, float %32, ptr addrspace(1) readonly %0, i32 %40, ptr addrspace(1) readonly %4, ptr nonnull align 4 %15, i64 8, i32 0, i32 0, i32 %9, i32 0, i32 %11, i32 7, i32 -1, i32 -1, i32 0, i1 false, i1 %14) #7
  %42 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 0
  %43 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 1
  %44 = bitcast ptr %7 to ptr
  %45 = bitcast ptr %7 to ptr
  %46 = load i32, ptr %45, align 8, !tbaa.struct !98
  %47 = getelementptr inbounds %struct.Seen, ptr %44, i64 0, i32 1
  %48 = load float, ptr %47, align 4, !tbaa.struct !96
  %49 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 0
  store i32 %42, ptr addrspace(1) %49, align 4, !tbaa !100, !alias.scope !102, !noalias !103
  %50 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 1
  store float %43, ptr addrspace(1) %50, align 4, !tbaa !104, !alias.scope !102, !noalias !103
  %51 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 9
  store i32 %46, ptr addrspace(1) %51, align 4, !tbaa !105, !alias.scope !102, !noalias !103
  %52 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 10
  store float %48, ptr addrspace(1) %52, align 4, !tbaa !106, !alias.scope !102, !noalias !103
  %53 = icmp eq i32 %42, 0
  br i1 %53, label %78, label %54

54:                                               ; preds = %6
  %55 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 9
  %56 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 8
  %57 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 7
  %58 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 6
  %59 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 5
  %60 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 3
  %61 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %41, 2
  %62 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 2
  store i32 %61, ptr addrspace(1) %62, align 4, !tbaa !107, !alias.scope !102, !noalias !103
  %63 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 3
  store i32 %60, ptr addrspace(1) %63, align 4, !tbaa !108, !alias.scope !102, !noalias !103
  %64 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 4
  store i32 %59, ptr addrspace(1) %64, align 4, !tbaa !109, !alias.scope !102, !noalias !103
  %65 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 5
  store i32 %58, ptr addrspace(1) %65, align 4, !tbaa !110, !alias.scope !102, !noalias !103
  %66 = icmp eq i32 %42, 1
  %67 = select fast i1 %66, <2 x float> %57, <2 x float> zeroinitializer
  %68 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 6, i64 0
  %69 = extractelement <2 x float> %67, i64 0
  store float %69, ptr addrspace(1) %68, align 4, !tbaa !86, !alias.scope !102, !noalias !103
  %70 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 6, i64 1
  %71 = extractelement <2 x float> %67, i64 1
  store float %71, ptr addrspace(1) %70, align 4, !tbaa !86, !alias.scope !102, !noalias !103
  %72 = select i1 %66, i1 %56, i1 false
  %73 = zext i1 %72 to i32
  %74 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 7
  store i32 %73, ptr addrspace(1) %74, align 4, !tbaa !111, !alias.scope !102, !noalias !103
  %75 = icmp eq i32 %42, 3
  %76 = select fast i1 %75, float %55, float 0.000000e+00
  %77 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %16, i32 8
  store float %76, ptr addrspace(1) %77, align 4, !tbaa !112, !alias.scope !102, !noalias !103
  br label %78

78:                                               ; preds = %6, %54
  call void @llvm.lifetime.end.p0(i64 -1, ptr %7)
  ret void
}

; Function Attrs: mustprogress nounwind willreturn
define void @moving(ptr addrspace(1) %0, ptr addrspace(1) noundef readonly nocapture "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly nocapture "air-buffer-no-alias" %2, ptr addrspace(2) noundef readonly align 4 nocapture dereferenceable(16) "air-buffer-no-alias" %3, ptr addrspace(1) %4, ptr addrspace(1) noundef readonly nocapture "air-buffer-no-alias" %5, i32 noundef %6) local_unnamed_addr #0 {
  %8 = alloca i64, align 8
  %9 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 0
  %10 = load i32, ptr addrspace(2) %9, align 4, !tbaa !69, !alias.scope !113, !noalias !116
  %11 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 1
  %12 = load i32, ptr addrspace(2) %11, align 4, !tbaa !82, !alias.scope !113, !noalias !116
  %13 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 3
  %14 = load i32, ptr addrspace(2) %13, align 4, !tbaa !83, !alias.scope !113, !noalias !116
  %15 = icmp ne i32 %14, 0
  %16 = bitcast ptr %8 to ptr
  call void @llvm.lifetime.start.p0(i64 -1, ptr %8)
  store i64 0, ptr %8, align 8
  %17 = zext i32 %6 to i64
  %18 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 0, i64 0
  %19 = load float, ptr addrspace(1) %18, align 4, !tbaa.struct !84, !alias.scope !122, !noalias !123
  %20 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 0, i64 1
  %21 = load float, ptr addrspace(1) %20, align 4, !tbaa.struct !90, !alias.scope !122, !noalias !123
  %22 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 0, i64 2
  %23 = load float, ptr addrspace(1) %22, align 4, !tbaa.struct !91, !alias.scope !122, !noalias !123
  %24 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 1
  %25 = load float, ptr addrspace(1) %24, align 4, !tbaa.struct !92, !alias.scope !122, !noalias !123
  %26 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 2, i64 0
  %27 = load float, ptr addrspace(1) %26, align 4, !tbaa.struct !93, !alias.scope !122, !noalias !123
  %28 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 2, i64 1
  %29 = load float, ptr addrspace(1) %28, align 4, !tbaa.struct !94, !alias.scope !122, !noalias !123
  %30 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 2, i64 2
  %31 = load float, ptr addrspace(1) %30, align 4, !tbaa.struct !95, !alias.scope !122, !noalias !123
  %32 = getelementptr inbounds %struct.Ray, ptr addrspace(1) %1, i64 %17, i32 3
  %33 = load float, ptr addrspace(1) %32, align 4, !tbaa.struct !96, !alias.scope !122, !noalias !123
  %34 = insertelement <3 x float> undef, float %19, i64 0
  %35 = insertelement <3 x float> %34, float %21, i64 1
  %36 = insertelement <3 x float> %35, float %23, i64 2
  %37 = insertelement <3 x float> undef, float %27, i64 0
  %38 = insertelement <3 x float> %37, float %29, i64 1
  %39 = insertelement <3 x float> %38, float %31, i64 2
  %40 = getelementptr inbounds %struct.Settings, ptr addrspace(2) %3, i64 0, i32 2
  %41 = load i32, ptr addrspace(2) %40, align 4, !tbaa !97, !alias.scope !113, !noalias !116
  %42 = getelementptr inbounds float, ptr addrspace(1) %5, i64 %17
  %43 = load float, ptr addrspace(1) %42, align 4, !tbaa !86, !alias.scope !124, !noalias !125
  %44 = call { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } @air.intersect.instancing.triangle_data.curve_data.primitive_motion.instance_motion.extended_limits(<3 x float> %36, <3 x float> %39, float %25, float %33, ptr addrspace(1) readonly %0, i32 %41, float %43, ptr addrspace(1) readonly %4, ptr nonnull align 4 %16, i64 8, i32 0, i32 0, i32 %10, i32 0, i32 %12, i32 7, i32 -1, i32 -1, i32 0, i1 false, i1 %15) #7
  %45 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 0
  %46 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 1
  %47 = bitcast ptr %8 to ptr
  %48 = bitcast ptr %8 to ptr
  %49 = load i32, ptr %48, align 8, !tbaa.struct !98
  %50 = getelementptr inbounds %struct.Seen, ptr %47, i64 0, i32 1
  %51 = load float, ptr %50, align 4, !tbaa.struct !96
  %52 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 0
  store i32 %45, ptr addrspace(1) %52, align 4, !tbaa !100, !alias.scope !126, !noalias !127
  %53 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 1
  store float %46, ptr addrspace(1) %53, align 4, !tbaa !104, !alias.scope !126, !noalias !127
  %54 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 9
  store i32 %49, ptr addrspace(1) %54, align 4, !tbaa !105, !alias.scope !126, !noalias !127
  %55 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 10
  store float %51, ptr addrspace(1) %55, align 4, !tbaa !106, !alias.scope !126, !noalias !127
  %56 = icmp eq i32 %45, 0
  br i1 %56, label %81, label %57

57:                                               ; preds = %7
  %58 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 9
  %59 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 8
  %60 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 7
  %61 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 6
  %62 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 5
  %63 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 3
  %64 = extractvalue { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } %44, 2
  %65 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 2
  store i32 %64, ptr addrspace(1) %65, align 4, !tbaa !107, !alias.scope !126, !noalias !127
  %66 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 3
  store i32 %63, ptr addrspace(1) %66, align 4, !tbaa !108, !alias.scope !126, !noalias !127
  %67 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 4
  store i32 %62, ptr addrspace(1) %67, align 4, !tbaa !109, !alias.scope !126, !noalias !127
  %68 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 5
  store i32 %61, ptr addrspace(1) %68, align 4, !tbaa !110, !alias.scope !126, !noalias !127
  %69 = icmp eq i32 %45, 1
  %70 = select fast i1 %69, <2 x float> %60, <2 x float> zeroinitializer
  %71 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 6, i64 0
  %72 = extractelement <2 x float> %70, i64 0
  store float %72, ptr addrspace(1) %71, align 4, !tbaa !86, !alias.scope !126, !noalias !127
  %73 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 6, i64 1
  %74 = extractelement <2 x float> %70, i64 1
  store float %74, ptr addrspace(1) %73, align 4, !tbaa !86, !alias.scope !126, !noalias !127
  %75 = select i1 %69, i1 %59, i1 false
  %76 = zext i1 %75 to i32
  %77 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 7
  store i32 %76, ptr addrspace(1) %77, align 4, !tbaa !111, !alias.scope !126, !noalias !127
  %78 = icmp eq i32 %45, 3
  %79 = select fast i1 %78, float %58, float 0.000000e+00
  %80 = getelementptr inbounds %struct.Hit, ptr addrspace(1) %2, i64 %17, i32 8
  store float %79, ptr addrspace(1) %80, align 4, !tbaa !112, !alias.scope !126, !noalias !127
  br label %81

81:                                               ; preds = %7, %57
  call void @llvm.lifetime.end.p0(i64 -1, ptr %8)
  ret void
}

; Function Attrs: mustprogress nofree norecurse nosync nounwind willreturn memory(argmem: readwrite)
define <{ i1, i1 }> @still_triangle(i32 noundef %0, i32 noundef %1, float noundef %2, <2 x float> noundef %3, ptr addrspace(5) noundef align 4 nocapture dereferenceable(8) %4) local_unnamed_addr #1 {
  %6 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %4, i64 0, i32 0
  %7 = load i32, ptr addrspace(5) %6, align 4, !tbaa !128
  %8 = add i32 %7, 1
  store i32 %8, ptr addrspace(5) %6, align 4, !tbaa !128
  %9 = extractelement <2 x float> %3, i64 0
  %10 = fadd fast float %9, %2
  %11 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %4, i64 0, i32 1
  store float %10, ptr addrspace(5) %11, align 4, !tbaa !130
  %12 = add i32 %1, %0
  %13 = and i32 %12, 1
  %14 = icmp ne i32 %13, 0
  %15 = insertvalue <{ i1, i1 }> undef, i1 %14, 0
  %16 = insertvalue <{ i1, i1 }> %15, i1 true, 1
  ret <{ i1, i1 }> %16
}

; Function Attrs: mustprogress nofree nosync nounwind willreturn memory(argmem: readwrite)
define <{ i1, i1 }> @still_curve(i32 noundef %0, i32 noundef %1, float noundef %2, float noundef %3, <3 x float> noundef %4, <3 x float> noundef %5, float noundef %6, float noundef %7, ptr addrspace(5) noundef align 4 nocapture dereferenceable(8) %8) local_unnamed_addr #2 {
  %10 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %8, i64 0, i32 0
  %11 = load i32, ptr addrspace(5) %10, align 4, !tbaa !128
  %12 = add i32 %11, 1
  store i32 %12, ptr addrspace(5) %10, align 4, !tbaa !128
  %13 = fadd fast float %3, %2
  %14 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %8, i64 0, i32 1
  store float %13, ptr addrspace(5) %14, align 4, !tbaa !130
  %15 = add i32 %1, %0
  %16 = and i32 %15, 1
  %17 = icmp eq i32 %16, 0
  %18 = fcmp fast ult float %2, %6
  %19 = select i1 %17, i1 true, i1 %18
  %20 = fcmp fast ugt float %2, %7
  %21 = select i1 %19, i1 true, i1 %20
  br i1 %21, label %26, label %22

22:                                               ; preds = %9
  %23 = fadd fast <3 x float> %5, %4
  %24 = fcmp fast une <3 x float> %23, zeroinitializer
  %25 = tail call i1 @air.any.v3i1(<3 x i1> %24) #8
  br label %26

26:                                               ; preds = %22, %9
  %27 = phi i1 [ false, %9 ], [ %25, %22 ]
  %28 = insertvalue <{ i1, i1 }> undef, i1 %27, 0
  %29 = insertvalue <{ i1, i1 }> %28, i1 true, 1
  ret <{ i1, i1 }> %29
}

; Function Attrs: mustprogress nofree norecurse nosync nounwind willreturn memory(argmem: readwrite)
define <{ i1, i1 }> @moving_triangle(i32 noundef %0, i32 noundef %1, float noundef %2, <2 x float> noundef %3, ptr addrspace(5) noundef align 4 nocapture dereferenceable(8) %4) local_unnamed_addr #1 {
  %6 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %4, i64 0, i32 0
  %7 = load i32, ptr addrspace(5) %6, align 4, !tbaa !128
  %8 = add i32 %7, 1
  store i32 %8, ptr addrspace(5) %6, align 4, !tbaa !128
  %9 = extractelement <2 x float> %3, i64 0
  %10 = fadd fast float %9, %2
  %11 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %4, i64 0, i32 1
  store float %10, ptr addrspace(5) %11, align 4, !tbaa !130
  %12 = add i32 %1, %0
  %13 = and i32 %12, 1
  %14 = icmp ne i32 %13, 0
  %15 = insertvalue <{ i1, i1 }> undef, i1 %14, 0
  %16 = insertvalue <{ i1, i1 }> %15, i1 true, 1
  ret <{ i1, i1 }> %16
}

; Function Attrs: mustprogress nofree norecurse nosync nounwind willreturn memory(argmem: readwrite)
define <{ i1, i1 }> @moving_curve(i32 noundef %0, i32 noundef %1, float noundef %2, float noundef %3, <3 x float> noundef %4, <3 x float> noundef %5, float noundef %6, ptr addrspace(5) noundef align 4 nocapture dereferenceable(8) %7) local_unnamed_addr #3 {
  %9 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %7, i64 0, i32 0
  %10 = load i32, ptr addrspace(5) %9, align 4, !tbaa !128
  %11 = add i32 %10, 1
  store i32 %11, ptr addrspace(5) %9, align 4, !tbaa !128
  %12 = fadd fast float %3, %2
  %13 = extractelement <3 x float> %4, i64 0
  %14 = extractelement <3 x float> %5, i64 0
  %15 = fadd fast float %12, %13
  %16 = fadd fast float %15, %6
  %17 = fadd fast float %16, %14
  %18 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %7, i64 0, i32 1
  store float %17, ptr addrspace(5) %18, align 4, !tbaa !130
  %19 = add i32 %1, %0
  %20 = and i32 %19, 1
  %21 = icmp ne i32 %20, 0
  %22 = insertvalue <{ i1, i1 }> undef, i1 %21, 0
  %23 = insertvalue <{ i1, i1 }> %22, i1 true, 1
  ret <{ i1, i1 }> %23
}

; Function Attrs: mustprogress nofree nosync nounwind willreturn memory(argmem: readwrite)
define <{ i1, i1, float }> @moving_ball(i32 noundef %0, <3 x float> noundef %1, <3 x float> noundef %2, float noundef %3, float noundef %4, float noundef %5, ptr addrspace(5) noundef align 4 nocapture dereferenceable(8) %6, ptr addrspace(1) noundef readonly nocapture "air-buffer-no-alias" %7) local_unnamed_addr #2 {
  %9 = zext i32 %0 to i64
  %10 = getelementptr inbounds [4 x float], ptr addrspace(1) %7, i64 %9, i64 0
  %11 = load float, ptr addrspace(1) %10, align 4, !alias.scope !131
  %12 = insertelement <3 x float> undef, float %11, i64 0
  %13 = getelementptr inbounds [4 x float], ptr addrspace(1) %7, i64 %9, i64 1
  %14 = load float, ptr addrspace(1) %13, align 4, !alias.scope !131
  %15 = insertelement <3 x float> %12, float %14, i64 1
  %16 = getelementptr inbounds [4 x float], ptr addrspace(1) %7, i64 %9, i64 2
  %17 = load float, ptr addrspace(1) %16, align 4, !alias.scope !131
  %18 = insertelement <3 x float> %15, float %17, i64 2
  %19 = getelementptr inbounds [4 x float], ptr addrspace(1) %7, i64 %9, i64 3
  %20 = load float, ptr addrspace(1) %19, align 4, !alias.scope !131
  %21 = insertelement <3 x float> <float poison, float 0.000000e+00, float 0.000000e+00>, float %3, i64 0
  %22 = fadd fast <3 x float> %21, %18
  %23 = fsub fast <3 x float> %1, %22
  %24 = tail call fast float @air.dot.v3f32(<3 x float> %2, <3 x float> %2) #8
  %25 = tail call fast float @air.dot.v3f32(<3 x float> %23, <3 x float> %2) #8
  %26 = tail call fast float @air.dot.v3f32(<3 x float> %23, <3 x float> %23) #8
  %27 = fmul fast float %20, %20
  %28 = fsub fast float %26, %27
  %29 = fmul fast float %25, %25
  %30 = fmul fast float %28, %24
  %31 = fsub fast float %29, %30
  %32 = tail call fast float @air.fast_fmax.f32(float %31, float 0.000000e+00) #8
  %33 = tail call fast float @air.fast_sqrt.f32(float %32) #8
  %34 = fadd fast float %33, %25
  %35 = fneg fast float %34
  %36 = fdiv fast float %35, %24
  %37 = fcmp fast oge float %31, 0.000000e+00
  %38 = fcmp fast oge float %36, %4
  %39 = select i1 %37, i1 %38, i1 false
  %40 = fcmp fast olt float %36, %5
  %41 = select i1 %39, i1 %40, i1 false
  br i1 %41, label %42, label %47

42:                                               ; preds = %8
  %43 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %6, i64 0, i32 1
  %44 = getelementptr inbounds %struct.Seen, ptr addrspace(5) %6, i64 0, i32 0
  %45 = load i32, ptr addrspace(5) %44, align 4, !tbaa !128
  %46 = add i32 %45, 1
  store i32 %46, ptr addrspace(5) %44, align 4, !tbaa !128
  store float %36, ptr addrspace(5) %43, align 4, !tbaa !130
  br label %47

47:                                               ; preds = %42, %8
  %48 = insertvalue <{ i1, i1, float }> undef, i1 %41, 0
  %49 = insertvalue <{ i1, i1, float }> %48, i1 true, 1
  %50 = insertvalue <{ i1, i1, float }> %49, float %36, 2
  ret <{ i1, i1, float }> %50
}

; Function Attrs: mustprogress nofree nosync nounwind willreturn memory(none)
declare i1 @air.any.v3i1(<3 x i1>) local_unnamed_addr #4

; Function Attrs: mustprogress nofree nosync nounwind willreturn memory(none)
declare float @air.dot.v3f32(<3 x float>, <3 x float>) local_unnamed_addr #4

; Function Attrs: mustprogress nofree nosync nounwind willreturn memory(none)
declare float @air.fast_sqrt.f32(float) local_unnamed_addr #4

; Function Attrs: mustprogress nofree nosync nounwind willreturn memory(none)
declare float @air.fast_fmax.f32(float, float) local_unnamed_addr #4

; Function Attrs: mustprogress nounwind willreturn
declare { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } @air.intersect.instancing.triangle_data.curve_data.extended_limits(<3 x float>, <3 x float>, float, float, ptr addrspace(1) readonly, i32, ptr addrspace(1) readonly, ptr, i64, i32, i32, i32, i32, i32, i32, i32, i32, i32, i1, i1) local_unnamed_addr #5

; Function Attrs: mustprogress nounwind willreturn
declare { i32, float, i32, i32, ptr addrspace(1), i32, i32, <2 x float>, i1, float } @air.intersect.instancing.triangle_data.curve_data.primitive_motion.instance_motion.extended_limits(<3 x float>, <3 x float>, float, float, ptr addrspace(1) readonly, i32, float, ptr addrspace(1) readonly, ptr, i64, i32, i32, i32, i32, i32, i32, i32, i32, i32, i1, i1) local_unnamed_addr #5

; Function Attrs: nocallback nofree nosync nounwind willreturn memory(argmem: readwrite)
declare void @llvm.lifetime.start.p0(i64 immarg, ptr nocapture) #6

; Function Attrs: nocallback nofree nosync nounwind willreturn memory(argmem: readwrite)
declare void @llvm.lifetime.end.p0(i64 immarg, ptr nocapture) #6

attributes #0 = { mustprogress nounwind willreturn "approx-func-fp-math"="true" "frame-pointer"="all" "min-legal-vector-width"="96" "no-builtins" "no-infs-fp-math"="true" "no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "unsafe-fp-math"="true" }
attributes #1 = { mustprogress nofree norecurse nosync nounwind willreturn memory(argmem: readwrite) "approx-func-fp-math"="true" "frame-pointer"="all" "min-legal-vector-width"="64" "no-builtins" "no-infs-fp-math"="true" "no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "unsafe-fp-math"="true" }
attributes #2 = { mustprogress nofree nosync nounwind willreturn memory(argmem: readwrite) "approx-func-fp-math"="true" "frame-pointer"="all" "min-legal-vector-width"="96" "no-builtins" "no-infs-fp-math"="true" "no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "unsafe-fp-math"="true" }
attributes #3 = { mustprogress nofree norecurse nosync nounwind willreturn memory(argmem: readwrite) "approx-func-fp-math"="true" "frame-pointer"="all" "min-legal-vector-width"="96" "no-builtins" "no-infs-fp-math"="true" "no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "unsafe-fp-math"="true" }
attributes #4 = { mustprogress nofree nosync nounwind willreturn memory(none) }
attributes #5 = { mustprogress nounwind willreturn }
attributes #6 = { nocallback nofree nosync nounwind willreturn memory(argmem: readwrite) }
attributes #7 = { nounwind willreturn }
attributes #8 = { nounwind willreturn memory(none) }

!llvm.module.flags = !{!0, !1, !2, !3, !4, !5, !6, !7, !8}
!air.kernel = !{!9, !21}
!air.intersection = !{!27, !38, !46, !47, !51}
!air.compile_options = !{!62, !63, !64}
!llvm.ident = !{!65}
!air.version = !{!66}
!air.language_version = !{!67}
!air.source_file_name = !{!68}

!0 = !{i32 2, !"SDK Version", [2 x i32] [i32 27, i32 3]}
!1 = !{i32 1, !"wchar_size", i32 4}
!2 = !{i32 7, !"frame-pointer", i32 2}
!3 = !{i32 7, !"air.max_device_buffers", i32 31}
!4 = !{i32 7, !"air.max_constant_buffers", i32 31}
!5 = !{i32 7, !"air.max_threadgroup_buffers", i32 31}
!6 = !{i32 7, !"air.max_textures", i32 128}
!7 = !{i32 7, !"air.max_read_write_textures", i32 8}
!8 = !{i32 7, !"air.max_samplers", i32 16}
!9 = !{ptr @curves, !10, !11}
!10 = !{}
!11 = !{!12, !13, !15, !17, !19, !20}
!12 = !{i32 0, !"air.instance_acceleration_structure", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"acceleration_structure<instancing>", !"air.arg_name", !"as"}
!13 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 1, !"air.struct_type_info", !14, !"air.arg_type_size", i32 32, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Ray", !"air.arg_name", !"rays"}
!14 = !{i32 0, i32 12, i32 0, !"packed_float3", !"o", i32 12, i32 4, i32 0, !"float", !"tmin", i32 16, i32 12, i32 0, !"packed_float3", !"d", i32 28, i32 4, i32 0, !"float", !"tmax"}
!15 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !16, !"air.arg_type_size", i32 48, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Hit", !"air.arg_name", !"out"}
!16 = !{i32 0, i32 4, i32 0, !"uint", !"type", i32 4, i32 4, i32 0, !"float", !"t", i32 8, i32 4, i32 0, !"uint", !"primitive", i32 12, i32 4, i32 0, !"uint", !"geometry", i32 16, i32 4, i32 0, !"uint", !"instance", i32 20, i32 4, i32 0, !"uint", !"user", i32 24, i32 8, i32 0, !"packed_float2", !"bary", i32 32, i32 4, i32 0, !"uint", !"front", i32 36, i32 4, i32 0, !"float", !"curve", i32 40, i32 4, i32 0, !"uint", !"seen", i32 44, i32 4, i32 0, !"float", !"last"}
!17 = !{i32 3, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 3, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !18, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Settings", !"air.arg_name", !"s"}
!18 = !{i32 0, i32 4, i32 0, !"uint", !"geometry_cull", i32 4, i32 4, i32 0, !"uint", !"opacity", i32 8, i32 4, i32 0, !"uint", !"mask", i32 12, i32 4, i32 0, !"uint", !"any"}
!19 = !{i32 4, !"air.intersection_function_table", !"air.location_index", i32 4, i32 1, !"air.read_write", !"air.arg_type_name", !"intersection_function_table<instancing, triangle_data, curve_data, extended_limits>", !"air.arg_name", !"table"}
!20 = !{i32 5, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!21 = !{ptr @moving, !10, !22}
!22 = !{!23, !13, !15, !17, !24, !25, !26}
!23 = !{i32 0, !"air.instance_acceleration_structure", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"acceleration_structure<instancing, primitive_motion, instance_motion>", !"air.arg_name", !"as"}
!24 = !{i32 4, !"air.intersection_function_table", !"air.location_index", i32 4, i32 1, !"air.read_write", !"air.arg_type_name", !"intersection_function_table<instancing, triangle_data, curve_data, primitive_motion, instance_motion, extended_limits>", !"air.arg_name", !"table"}
!25 = !{i32 5, !"air.buffer", !"air.location_index", i32 5, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"times"}
!26 = !{i32 6, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!27 = !{ptr @still_triangle, !28, !31, !"air.triangle", !"air.instancing", !"air.triangle_data", !"air.curve_data", !"air.extended_limits"}
!28 = !{!29, !30}
!29 = !{!"air.accept_intersection", !"air.arg_type_name", !"bool", !"air.arg_name", !"accept"}
!30 = !{!"air.continue_search", !"air.arg_type_name", !"bool", !"air.arg_name", !"on"}
!31 = !{!32, !33, !34, !35, !36}
!32 = !{i32 0, !"air.primitive_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"p"}
!33 = !{i32 1, !"air.instance_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!34 = !{i32 2, !"air.distance", !"air.arg_type_name", !"float", !"air.arg_name", !"t"}
!35 = !{i32 3, !"air.barycentric_coord", !"air.arg_type_name", !"float2", !"air.arg_name", !"b"}
!36 = !{i32 4, !"air.payload", !"air.struct_type_info", !37, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Seen", !"air.arg_name", !"seen"}
!37 = !{i32 0, i32 4, i32 0, !"uint", !"count", i32 4, i32 4, i32 0, !"float", !"last"}
!38 = !{ptr @still_curve, !28, !39, !"air.curve", !"air.instancing", !"air.triangle_data", !"air.curve_data", !"air.extended_limits"}
!39 = !{!32, !33, !34, !40, !41, !42, !43, !44, !45}
!40 = !{i32 3, !"air.curve_parameter", !"air.arg_type_name", !"float", !"air.arg_name", !"u"}
!41 = !{i32 4, !"air.origin", !"air.arg_type_name", !"float3", !"air.arg_name", !"o"}
!42 = !{i32 5, !"air.direction", !"air.arg_type_name", !"float3", !"air.arg_name", !"d"}
!43 = !{i32 6, !"air.min_distance", !"air.arg_type_name", !"float", !"air.arg_name", !"nearest"}
!44 = !{i32 7, !"air.max_distance", !"air.arg_type_name", !"float", !"air.arg_name", !"farthest"}
!45 = !{i32 8, !"air.payload", !"air.struct_type_info", !37, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Seen", !"air.arg_name", !"seen"}
!46 = !{ptr @moving_triangle, !28, !31, !"air.triangle", !"air.instancing", !"air.triangle_data", !"air.curve_data", !"air.primitive_motion", !"air.instance_motion", !"air.extended_limits"}
!47 = !{ptr @moving_curve, !28, !48, !"air.curve", !"air.instancing", !"air.triangle_data", !"air.curve_data", !"air.primitive_motion", !"air.instance_motion", !"air.extended_limits"}
!48 = !{!32, !33, !34, !40, !41, !42, !49, !50}
!49 = !{i32 6, !"air.time", !"air.arg_type_name", !"float", !"air.arg_name", !"when"}
!50 = !{i32 7, !"air.payload", !"air.struct_type_info", !37, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Seen", !"air.arg_name", !"seen"}
!51 = !{ptr @moving_ball, !52, !54, !"air.bounding_box", !"air.instancing", !"air.triangle_data", !"air.curve_data", !"air.primitive_motion", !"air.instance_motion", !"air.extended_limits"}
!52 = !{!29, !30, !53}
!53 = !{!"air.distance", !"air.arg_type_name", !"float", !"air.arg_name", !"t"}
!54 = !{!32, !55, !56, !57, !58, !59, !60, !61}
!55 = !{i32 1, !"air.origin", !"air.arg_type_name", !"float3", !"air.arg_name", !"from"}
!56 = !{i32 2, !"air.direction", !"air.arg_type_name", !"float3", !"air.arg_name", !"d"}
!57 = !{i32 3, !"air.time", !"air.arg_type_name", !"float", !"air.arg_name", !"when"}
!58 = !{i32 4, !"air.min_distance", !"air.arg_type_name", !"float", !"air.arg_name", !"nearest"}
!59 = !{i32 5, !"air.max_distance", !"air.arg_type_name", !"float", !"air.arg_name", !"farthest"}
!60 = !{i32 6, !"air.payload", !"air.struct_type_info", !37, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Seen", !"air.arg_name", !"seen"}
!61 = !{i32 7, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"packed_float4", !"air.arg_name", !"balls"}
!62 = !{!"air.compile.denorms_disable"}
!63 = !{!"air.compile.fast_math_enable"}
!64 = !{!"air.compile.framebuffer_fetch_enable"}
!65 = !{!"Apple metal version 32023.928 (metalfe-32023.928.1)"}
!66 = !{i32 2, i32 8, i32 0}
!67 = !{!"Metal", i32 3, i32 1, i32 0}
!68 = !{!"app_motion.metal"}
!69 = !{!70, !71, i64 0}
!70 = !{!"_ZTS8Settings", !71, i64 0, !71, i64 4, !71, i64 8, !71, i64 12}
!71 = !{!"int", !72, i64 0}
!72 = !{!"omnipotent char", !73, i64 0}
!73 = !{!"Simple C++ TBAA"}
!74 = !{!75}
!75 = distinct !{!75, !76, !"air-alias-scope-arg(3)"}
!76 = distinct !{!76, !"air-alias-scopes(curves)"}
!77 = !{!78, !79, !80, !81}
!78 = distinct !{!78, !76, !"air-alias-scope-arg(0)"}
!79 = distinct !{!79, !76, !"air-alias-scope-arg(1)"}
!80 = distinct !{!80, !76, !"air-alias-scope-arg(2)"}
!81 = distinct !{!81, !76, !"air-alias-scope-arg(4)"}
!82 = !{!70, !71, i64 4}
!83 = !{!70, !71, i64 12}
!84 = !{i64 0, i64 12, !85, i64 12, i64 4, !86, i64 16, i64 12, !85, i64 28, i64 4, !86}
!85 = !{!72, !72, i64 0}
!86 = !{!87, !87, i64 0}
!87 = !{!"float", !72, i64 0}
!88 = !{!79}
!89 = !{!78, !80, !75, !81}
!90 = !{i64 0, i64 8, !85, i64 8, i64 4, !86, i64 12, i64 12, !85, i64 24, i64 4, !86}
!91 = !{i64 0, i64 4, !85, i64 4, i64 4, !86, i64 8, i64 12, !85, i64 20, i64 4, !86}
!92 = !{i64 0, i64 4, !86, i64 4, i64 12, !85, i64 16, i64 4, !86}
!93 = !{i64 0, i64 12, !85, i64 12, i64 4, !86}
!94 = !{i64 0, i64 8, !85, i64 8, i64 4, !86}
!95 = !{i64 0, i64 4, !85, i64 4, i64 4, !86}
!96 = !{i64 0, i64 4, !86}
!97 = !{!70, !71, i64 8}
!98 = !{i64 0, i64 4, !99, i64 4, i64 4, !86}
!99 = !{!71, !71, i64 0}
!100 = !{!101, !71, i64 0}
!101 = !{!"_ZTS3Hit", !71, i64 0, !87, i64 4, !71, i64 8, !71, i64 12, !71, i64 16, !71, i64 20, !72, i64 24, !71, i64 32, !87, i64 36, !71, i64 40, !87, i64 44}
!102 = !{!80}
!103 = !{!78, !79, !75, !81}
!104 = !{!101, !87, i64 4}
!105 = !{!101, !71, i64 40}
!106 = !{!101, !87, i64 44}
!107 = !{!101, !71, i64 8}
!108 = !{!101, !71, i64 12}
!109 = !{!101, !71, i64 16}
!110 = !{!101, !71, i64 20}
!111 = !{!101, !71, i64 32}
!112 = !{!101, !87, i64 36}
!113 = !{!114}
!114 = distinct !{!114, !115, !"air-alias-scope-arg(3)"}
!115 = distinct !{!115, !"air-alias-scopes(moving)"}
!116 = !{!117, !118, !119, !120, !121}
!117 = distinct !{!117, !115, !"air-alias-scope-arg(0)"}
!118 = distinct !{!118, !115, !"air-alias-scope-arg(1)"}
!119 = distinct !{!119, !115, !"air-alias-scope-arg(2)"}
!120 = distinct !{!120, !115, !"air-alias-scope-arg(4)"}
!121 = distinct !{!121, !115, !"air-alias-scope-arg(5)"}
!122 = !{!118}
!123 = !{!117, !119, !114, !120, !121}
!124 = !{!121}
!125 = !{!117, !118, !119, !114, !120}
!126 = !{!119}
!127 = !{!117, !118, !114, !120, !121}
!128 = !{!129, !71, i64 0}
!129 = !{!"_ZTS4Seen", !71, i64 0, !87, i64 4}
!130 = !{!129, !87, i64 4}
!131 = !{!132}
!132 = distinct !{!132, !133, !"air-alias-scope-arg(7)"}
!133 = distinct !{!133, !"air-alias-scopes(moving_ball)"}
