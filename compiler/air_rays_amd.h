/* SPDX-License-Identifier: MIT
 * air_rays_amd: the walk through a scene with RDNA4's ray accelerators, as LLVM text. Part of air_rays_nv.cpp, whose write_walk
 * has what comes before and after: this goes from "set:" to where %place and %hit0 to %hit3 say what the ray met.
 *
 * It follows Mesa's radv_build_ray_traversal_gfx12 (MIT). The card looks at one node of eight children (metal/rays_amd.h) at a time and
 * sorts those the ray goes through; its stack is in threadgroup memory, with an instruction of its own. When that is full, the walk
 * goes on from the nodes' parents instead.
 */
void
amd_slots(Text &t)
{
   for (const char *v : {"stack", "cur", "prev", "parent", "place", "top", "bottom", "steps"})
      t("  %%w.%s = alloca i32", v);
   for (const char *v : {"o", "d"})
      t("  %%w.%s = alloca <4 x i32>", v);
   t("  %%w.second = alloca i1");
   t("  %%w.base = alloca <2 x i32>");
}
void
amd_walk(Text &t, bool instancing, bool moves)
{
   const unsigned none = 0xffffffffu, end = 0xfffffffeu, skip = 0xfffffff9u, root = 5, no_instance = 0xfffffffeu;
   t("set:");
   t("  %%root.n = load i64, ptr addrspace(1) %%as, align 8");
   t("  %%root.8 = lshr i64 %%root.n, 3");
   t("  %%root = bitcast i64 %%root.8 to <2 x i32>");
   t("  %%records.at = getelementptr inbounds i8, ptr addrspace(1) %%as, i64 %d", (int)offsetof(struct wf_rays_head, records));
   t("  %%records = load ptr addrspace(1), ptr addrspace(1) %%records.at, align 8");
   t("  %%flags.at = getelementptr inbounds i8, ptr addrspace(1) %%as, i64 %d", (int)offsetof(struct wf_rays_head, flags));
   t("  %%flags = load i32, ptr addrspace(1) %%flags.at, align 4");
   if (instancing) { /* the ray's mask in the card's 8 bits: rays_nvidia.h */
      for (unsigned half = 0; half < 2; half++) {
         t("  %%masks%u.at = getelementptr inbounds i8, ptr addrspace(1) %%as, i64 %d", half,
           (int)(offsetof(struct wf_rays_head, masks) + 16 * half));
         t("  %%masks%u = load <4 x i32>, ptr addrspace(1) %%masks%u.at, align 16", half, half);
      }
      std::string sum = "0";
      for (unsigned i = 0; i < WF_RAYS_MASKS; i++) {
         t("  %%mask%u.w = extractelement <4 x i32> %%masks%u, i32 %u", i, i / 4, i % 4);
         t("  %%mask%u.a = and i32 %%mask%u.w, %%mask", i, i);
         t("  %%mask%u.c = icmp ne i32 %%mask%u.a, 0", i, i);
         t("  %%mask%u.b = select i1 %%mask%u.c, i32 %u, i32 0", i, i, 1u << i);
         t("  %%mask%u.s = or i32 %%mask%u.b, %s", i, i, sum.c_str());
         sum = "%mask" + std::to_string(i) + ".s";
      }
      t("  %%mask8 = or i32 %s, 0", sum.c_str());
      t("  %%unseen = icmp eq i32 %%mask8, 0");
      t("  %%mixed.f = and i32 %%flags, %u", WF_RAYS_MIXED_MASKS);
      t("  %%mixed = icmp ne i32 %%mixed.f, 0");
   } else {
      t("  %%mask8 = add i32 255, 0");
      t("  %%unseen = and i1 false, false");
      t("  %%mixed = and i1 false, false");
   }
   t("  %%forced.no = icmp eq i32 %%forced, 0");
   t("  %%forced.opaque = icmp eq i32 %%forced, 1");
   /* nothing is over before the walk says so */
   t("  %%to0.0 = add i32 1, 0");
   t("  %%to0.1 = add i32 0, 0");
   for (const char *v : {"o", "d"})
      t("  %%%s.i = bitcast <3 x float> %%%s to <3 x i32>\n"
        "  %%%s.4 = shufflevector <3 x i32> %%%s.i, <3 x i32> zeroinitializer, <4 x i32> <i32 0, i32 1, i32 2, i32 3>\n"
        "  store <4 x i32> %%%s.4, ptr %%w.%s", v, v, v, v, v, v);
   t("  store i1 false, ptr %%w.second");
   t("  store <2 x i32> %%root, ptr %%w.base");
   t("  %%stack.new = call i32 @%s()", MF_AIR_RAY_STACK_START);
   t("  store i32 %%stack.new, ptr %%w.stack");
   t("  store i32 %u, ptr %%w.cur", root);
   for (const char *v : {"prev", "parent", "top"})
      t("  store i32 %u, ptr %%w.%s", none, v);
   t("  store i32 %u, ptr %%w.bottom", no_instance);
   t("  store i32 0, ptr %%w.place");
   t("  store i32 0, ptr %%w.steps");
   t("  %%root.none = icmp eq i64 %%root.n, 0"); /* not built */
   t("  %%nothing = or i1 %%unseen, %%root.none");
   t("  br i1 %%nothing, label %%over, label %%ask");

   t("ask:");
   t("  %%now.t = load float, ptr %%v.best");
   t("  br label %%step");
   t("step:"); /* one node. A walk that never ends would hang the card, so there is a limit that no scene comes near */
   for (const char *v : {"stack", "cur", "prev", "top", "bottom", "steps"})
      t("  %%s.%s = load i32, ptr %%w.%s", v, v);
   t("  %%steps.1 = add i32 %%s.steps, 1");
   t("  store i32 %%steps.1, ptr %%w.steps");
   t("  %%end.0 = icmp eq i32 %%s.cur, %u", end);
   t("  %%end.1 = icmp ugt i32 %%s.steps, 65535");
   t("  %%end = or i1 %%end.0, %%end.1");
   t("  br i1 %%end, label %%over, label %%leave");
   /* out of an instance: the stack says so, or its root has no other parent */
   t("leave:");
   t("  %%leave.0 = icmp slt i32 %%s.stack, 0");
   t("  %%lost = icmp eq i32 %%s.cur, %u", none);
   t("  %%leave.1 = icmp eq i32 %%s.prev, %%s.bottom");
   t("  %%leave.2 = and i1 %%lost, %%leave.1");
   t("  %%leave.3 = or i1 %%leave.0, %%leave.2");
   t("  br i1 %%leave.3, label %%outside, label %%stay");
   t("outside:");
   t("  %%left.stack = or i32 %%s.stack, %u", 1u << 31);
   t("  store i32 %%left.stack, ptr %%w.stack");
   t("  store i32 %u, ptr %%w.bottom", no_instance);
   t("  store <2 x i32> %%root, ptr %%w.base");
   t("  store <4 x i32> %%o.4, ptr %%w.o");
   t("  store <4 x i32> %%d.4, ptr %%w.d");
   t("  br label %%stay");
   t("stay:");
   t("  %%y.prev = phi i32 [ %%s.prev, %%leave ], [ %%s.top, %%outside ]");
   t("  br i1 %%lost, label %%back, label %%look.at");
   /* the stack was too small: up to the parent, whose next child it will be. For that the parent has to sort as it did before */
   t("back:");
   t("  %%back.inner.0 = and i32 %%y.prev, 4");
   t("  %%back.inner = icmp ne i32 %%back.inner.0, 0");
   t("  br i1 %%back.inner, label %%back.node, label %%back.leaf");
   t("back.node:");
   t("  %%back.inst.0 = and i32 %%y.prev, 2");
   t("  %%back.inst = icmp ne i32 %%back.inst.0, 0");
   t("  %%back.off = select i1 %%back.inst, i64 8, i64 -32"); /* of parent_id, less the type's bits */
   t("  %%back.base.2 = load <2 x i32>, ptr %%w.base");
   t("  %%back.base = bitcast <2 x i32> %%back.base.2 to i64");
   t("  %%back.prev = zext i32 %%y.prev to i64");
   t("  %%back.sum = add i64 %%back.base, %%back.prev");
   t("  %%back.bytes = shl i64 %%back.sum, 3");
   t("  %%back.low = and i64 %%back.bytes, 281474976710655"); /* without an instance's flags */
   t("  %%back.at.n = add i64 %%back.low, %%back.off");
   t("  %%back.at = inttoptr i64 %%back.at.n to ptr addrspace(1)");
   t("  %%back.up = load i32, ptr addrspace(1) %%back.at, align 4");
   t("  br label %%back.on");
   t("back.leaf:");
   t("  %%back.kept = load i32, ptr %%w.parent");
   t("  br label %%back.on");
   t("back.on:");
   t("  %%back.to = phi i32 [ %%back.up, %%back.node ], [ %%back.kept, %%back.leaf ]");
   t("  %%back.none = icmp eq i32 %%back.to, %u", none);
   t("  br i1 %%back.none, label %%over, label %%look.at");

   t("look.at:");
   t("  %%node = phi i32 [ %%s.cur, %%stay ], [ %%back.to, %%back.on ]");
   t("  %%from = phi i32 [ %u, %%stay ], [ %%y.prev, %%back.on ]", none);
   t("  %%test.t = phi float [ %%now.t, %%stay ], [ %%tmax, %%back.on ]");
   t("  store i32 %%node, ptr %%w.prev");
   t("  %%base = load <2 x i32>, ptr %%w.base");
   t("  %%test.i = bitcast float %%test.t to i32");
   t("  %%q.0 = shufflevector <2 x i32> %%base, <2 x i32> zeroinitializer, <4 x i32> <i32 0, i32 1, i32 2, i32 3>");
   t("  %%q.1 = insertelement <4 x i32> %%q.0, i32 %%mask8, i32 2");
   t("  %%q.2 = insertelement <4 x i32> %%q.1, i32 %%test.i, i32 3");
   t("  %%w.o4 = load <4 x i32>, ptr %%w.o");
   t("  %%w.d4 = load <4 x i32>, ptr %%w.d");
   const char *answer = "{ <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32> }";
   t("  %%a = call %s @%s(<4 x i32> %%q.2, <4 x i32> %%w.o4, <4 x i32> %%w.d4, i32 %%node)", answer, MF_AIR_RAY_NODE);
   const char *names[] = {"r.lo", "r.hi", "r.more", "r.o", "r.d"};
   for (unsigned i = 0; i < 5; i++)
      t("  %%%s = extractvalue %s %%a, %u", names[i], answer, i);
   for (unsigned i = 0; i < 8; i++)
      t("  %%got%u = extractelement <4 x i32> %%r.%s, i32 %u", i, i < 4 ? "lo" : "hi", i % 4);
   t("  store <4 x i32> %%r.o, ptr %%w.o");
   t("  store <4 x i32> %%r.d, ptr %%w.d");
   t("  %%is.inner.0 = and i32 %%node, 4");
   t("  %%is.inner = icmp ne i32 %%is.inner.0, 0");
   t("  br i1 %%is.inner, label %%inner, label %%leaf");
   t("inner:");
   t("  %%is.inst.0 = and i32 %%node, 2");
   t("  %%is.inst = icmp ne i32 %%is.inst.0, 0");
   t("  br i1 %%is.inst, label %%instance, label %%box.node");
   t("box.node:");
   t("  store i32 %%node, ptr %%w.parent");
   t("  br label %%push");
   t("instance:");
   t("  %%in.place = and i32 %%got6, 16777215");
   t("  %%past = icmp eq i32 %%got7, %u", none);
   if (moves) { /* The card has tested the box of all that it goes through, in the world's space. Here the ray gets into the instance's. */
      t("  br i1 %%past, label %%instance.past, label %%instance.how");
      t("instance.how:");
      t("  %%in.place.w = zext i32 %%in.place to i64");
      t("  %%in.record = getelementptr inbounds [%u x i8], ptr addrspace(1) %%records, i64 %%in.place.w", (unsigned)sizeof(struct wf_rays_record));
      t("  %%in.flags.at = getelementptr inbounds i8, ptr addrspace(1) %%in.record, i64 %d", (int)offsetof(struct wf_rays_record, flags));
      t("  %%in.flags = load i32, ptr addrspace(1) %%in.flags.at, align 4");
      t("  %%in.moving.0 = and i32 %%in.flags, %u", WF_RAYS_MOVING);
      t("  %%in.moving = icmp ne i32 %%in.moving.0, 0");
      t("  br i1 %%in.moving, label %%instance.moves, label %%instance.in");
      t("instance.moves:");
      t("  %%in.ok.0 = call i32 @air2nir.ray_moved(ptr addrspace(1) %%in.record, float %%time, ptr %%v.world, ptr %%v.ray)");
      t("  %%in.ok = icmp ne i32 %%in.ok.0, 0");
      t("  br i1 %%in.ok, label %%instance.moved, label %%instance.past");
      t("instance.moved:");
      for (const char *v : {"o", "d"}) {
         std::string last = "zeroinitializer";
         for (unsigned i = 0; i < 3; i++) {
            t("  %%in.%s%u.at = getelementptr inbounds i32, ptr %%v.ray, i64 %u", v, i, i + (*v == 'o' ? 0 : 3));
            t("  %%in.%s%u = load i32, ptr %%in.%s%u.at, align 4", v, i, v, i);
            t("  %%in.%s%u.v = insertelement <4 x i32> %s, i32 %%in.%s%u, i32 %u", v, i, last.c_str(), v, i, i);
            last = std::string("%in.") + v + std::to_string(i) + ".v";
         }
         t("  store <4 x i32> %s, ptr %%w.%s", last.c_str(), v);
      }
      t("  br label %%instance.in");
   } else {
      t("  br i1 %%past, label %%instance.past, label %%instance.in");
   }
   t("instance.past:");
   t("  store <4 x i32> %%o.4, ptr %%w.o");
   t("  store <4 x i32> %%d.4, ptr %%w.d");
   t("  %%past.hi = insertelement <4 x i32> %%r.hi, i32 %u, i32 3", skip);
   t("  br label %%push");
   t("instance.in:");
   t("  %%in.base = shufflevector <4 x i32> %%r.lo, <4 x i32> undef, <2 x i32> <i32 2, i32 3>");
   t("  store <2 x i32> %%in.base, ptr %%w.base");
   t("  store i32 %%in.place, ptr %%w.place");
   t("  store i32 %u, ptr %%w.bottom", root);
   t("  store i32 %%node, ptr %%w.top");
   t("  %%in.hi.0 = insertelement <4 x i32> %%r.hi, i32 %u, i32 2", skip);
   t("  %%in.hi = insertelement <4 x i32> %%in.hi.0, i32 %u, i32 3", root);
   t("  br label %%push");

   /* A leaf has a box, or one or two triangles: the nearer one first, and then the node again for the other */
   t("leaf:");
   t("  %%box = icmp slt i32 %%got1, 0");
   t("  %%lt0 = bitcast i32 %%got0 to float");
   t("  %%lt1 = bitcast i32 %%got4 to float");
   t("  %%first.0 = fcmp olt float %%lt0, %%lt1");
   t("  %%t.far = select i1 %%first.0, float %%lt1, float %%lt0");
   t("  %%second = load i1, ptr %%w.second");
   t("  %%second.no = xor i1 %%second, true");
   t("  %%far.in = fcmp olt float %%t.far, %%now.t");
   t("  %%twice.0 = and i1 %%second.no, %%far.in");
   t("  %%tri.0 = xor i1 %%box, true");
   t("  %%twice = and i1 %%twice.0, %%tri.0");
   t("  store i1 %%twice, ptr %%w.second");
   t("  %%use.0 = xor i1 %%first.0, %%second");
   t("  %%m.t = select i1 %%use.0, float %%lt0, float %%lt1");
   t("  %%m.u = select i1 %%use.0, i32 %%got1, i32 %%got5");
   t("  %%m.v = select i1 %%use.0, i32 %%got2, i32 %%got6");
   t("  %%m.k = select i1 %%use.0, i32 %%got3, i32 %%got7");
   t("  %%m.near = fcmp olt float %%m.t, %%now.t");
   t("  %%m.far = fcmp olt float %%tmin, %%m.t");
   t("  %%m.in = and i1 %%m.near, %%m.far");
   t("  %%meets = or i1 %%m.in, %%box");
   t("  %%kind.k = select i1 %%box, i32 %%got3, i32 %%m.k");
   t("  %%l.hit0 = lshr i32 %%kind.k, 1");
   t("  %%l.hit1 = bitcast float %%m.t to i32");
   t("  %%m.u.a = and i32 %%m.u, 2147483647");
   t("  %%m.side = shl i32 %%m.k, 31");
   t("  %%l.hit2 = or i32 %%m.u.a, %%m.side"); /* the sign: from behind */
   t("  %%l.hit3 = and i32 %%m.v, 2147483647");
   t("  %%leaf.next = select i1 %%twice, i32 %%node, i32 %u", skip);
   t("  %%leaf.hi.0 = insertelement <4 x i32> %%r.hi, i32 %u, i32 2", skip);
   t("  %%leaf.hi = insertelement <4 x i32> %%leaf.hi.0, i32 %%leaf.next, i32 3");
   t("  br label %%push");

   t("push:");
   t("  %%p.hi = phi <4 x i32> [ %%r.hi, %%box.node ], [ %%past.hi, %%instance.past ], [ %%in.hi, %%instance.in ], [ %%leaf.hi, %%leaf ]");
   t("  %%p.last = phi i32 [ %%from, %%box.node ], [ %u, %%instance.past ], [ %u, %%instance.in ], [ %u, %%leaf ]", none, none, none);
   t("  %%p.meets = phi i1 [ false, %%box.node ], [ false, %%instance.past ], [ false, %%instance.in ], [ %%meets, %%leaf ]");
   t("  %%p.box = phi i1 [ false, %%box.node ], [ false, %%instance.past ], [ false, %%instance.in ], [ %%box, %%leaf ]");
   for (unsigned i = 0; i < 4; i++)
      t("  %%hit%u = phi i32 [ 0, %%box.node ], [ 0, %%instance.past ], [ 0, %%instance.in ], [ %%l.hit%u, %%leaf ]", i, i);
   t("  %%p.stack = load i32, ptr %%w.stack");
   t("  %%n = call <4 x i32> @%s(i32 %%p.stack, i32 %%p.last, <4 x i32> %%r.lo, <4 x i32> %%p.hi)", MF_AIR_RAY_STACK);
   t("  %%n.stack = extractelement <4 x i32> %%n, i32 0");
   t("  %%n.cur = extractelement <4 x i32> %%n, i32 1");
   t("  store i32 %%n.stack, ptr %%w.stack");
   t("  store i32 %%n.cur, ptr %%w.cur");
   t("  br i1 %%p.meets, label %%met, label %%step");
   t("met:");
   t("  %%tri = xor i1 %%p.box, true");
   t("  %%met.place = load i32, ptr %%w.place");
   t("  %%met.place.1 = add i32 %%met.place, 1");
   t("  %%place = insertelement <4 x i32> zeroinitializer, i32 %%met.place.1, i32 1");
   t("  br label %%which");
}
