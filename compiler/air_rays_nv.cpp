/*
 * SPDX-License-Identifier: MIT
 * air_rays_nv: Metal's intersector in compute kernels, for Nvidia's ray tracing cores (TTU).
 *
 * AIR has one call for a ray, air.intersect with a suffix for each tag of the intersector. It becomes a function here, written
 * as LLVM text: a loop that puts a question to the cores (MF_AIR_RAY_SESSION), looks at what they met, and lets the scene's
 * intersection function judge it. There are no calls through pointers on the card as we use it, so the function switches over
 * all intersection functions of the pipeline that fit the call (its tags, its payload's size); which one it is comes from the
 * intersection function table in memory (include/rays_nvidia.h). air2nir then inlines everything into the kernel.
 *
 * How the cores are asked, and what they answer, is from Mesa's merge request 43624 (ltntpxl, MIT) and SexOS (rays.comp, MIT).
 */
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "llvm-c/Core.h"
#include "llvm/AsmParser/Parser.h"
#include "llvm/Bitcode/BitcodeReader.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/Module.h"
#include "llvm/Linker/Linker.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include "air2nir.h"
#include "air_rays_nv.h"
#include "rays_nvidia.h"

static bool g_amd; /* mf_air_rays_amd */

using namespace llvm;

namespace {

constexpr unsigned RAY_DATA = 5; /* AIR's address space for payloads in intersection functions */

/* a payload's pointer as one into thread memory, where the caller has it */
struct ThreadPayload : ValueMapTypeRemapper {
   Type *remapType(Type *t) override
   {
      if (auto *p = dyn_cast<PointerType>(t))
         return p->getAddressSpace() == RAY_DATA ? PointerType::get(t->getContext(), 0) : t;
      if (auto *f = dyn_cast<FunctionType>(t)) {
         SmallVector<Type *, 16> args;
         for (Type *a : f->params())
            args.push_back(remapType(a));
         return FunctionType::get(remapType(f->getReturnType()), args, f->isVarArg());
      }
      return t;
   }
};

bool
takes_ray_data(const Function &f)
{
   return any_of(f.args(), [](const Argument &a) { return a.getType()->isPointerTy() && a.getType()->getPointerAddressSpace() == RAY_DATA; });
}

/* Makes every function that takes ray_data take thread memory instead. */
void
move_payloads(Module &m)
{
   std::vector<Function *> old;
   for (Function &f : m)
      if (!f.isDeclaration() && takes_ray_data(f))
         old.push_back(&f);
   if (old.empty())
      return;
   ThreadPayload types;
   ValueToValueMapTy map;
   for (Function *f : old) {
      auto *n = Function::Create(cast<FunctionType>(types.remapType(f->getFunctionType())), f->getLinkage(), f->getAddressSpace(), "", &m);
      n->takeName(f);
      map[f] = n;
   }
   for (Function *f : old) {
      auto *n = cast<Function>(map[f]);
      auto to = n->arg_begin();
      for (Argument &a : f->args()) {
         to->setName(a.getName());
         map[&a] = &*to++;
      }
      SmallVector<ReturnInst *, 4> returns;
      CloneFunctionInto(n, f, map, CloneFunctionChangeType::GlobalChanges, returns, "", nullptr, &types);
      /* memcpy and the like have the address spaces in their names */
      for (Instruction &i : make_early_inc_range(instructions(n))) {
         auto *call = dyn_cast<CallInst>(&i);
         Function *callee = call ? dyn_cast<Function>(call->getCalledOperand()) : nullptr;
         if (!callee || !callee->isIntrinsic() || callee->getFunctionType() == call->getFunctionType())
            continue;
         SmallVector<Type *, 4> over;
#if LLVM_VERSION_MAJOR >= 23
         if (Intrinsic::isSignatureValid(callee->getIntrinsicID(), call->getFunctionType(), over))
#else
         SmallVector<Intrinsic::IITDescriptor, 8> table;
         Intrinsic::getIntrinsicInfoTableEntries(callee->getIntrinsicID(), table);
         ArrayRef<Intrinsic::IITDescriptor> rest = table;
         if (Intrinsic::matchIntrinsicSignature(call->getFunctionType(), rest, over) == Intrinsic::MatchIntrinsicTypes_Match)
#endif
            call->setCalledFunction(Intrinsic::getOrInsertDeclaration(&m, callee->getIntrinsicID(), over));
      }
   }
   for (Function *f : old) {
      /* what is left are the module's lists of its functions, and calls from kernels, which there are none of */
      if (f->isUsedByMetadata()) {
         Value *to = map[f]; /* the next line can take the entry away: the map follows its keys */
         f->replaceNonMetadataUsesWith(PoisonValue::get(f->getType()));
         ValueAsMetadata::handleRAUW(f, to);
      } else {
         f->replaceAllUsesWith(PoisonValue::get(f->getType()));
      }
      f->eraseFromParent();
   }
}

StringRef
text(const Metadata *m)
{
   auto *s = dyn_cast_or_null<MDString>(m);
   return s ? s->getString() : StringRef();
}

int64_t
number(const Metadata *m, int64_t otherwise)
{
   auto *c = dyn_cast_or_null<ConstantAsMetadata>(m);
   auto *i = c ? dyn_cast<ConstantInt>(c->getValue()) : nullptr;
   return i ? i->getSExtValue() : otherwise;
}

/* the operand behind a key in one of AIR's lists */
const Metadata *
after(const MDNode *n, StringRef key)
{
   for (unsigned i = 0; i + 1 < n->getNumOperands(); i++)
      if (text(n->getOperand(i)) == key)
         return n->getOperand(i + 1);
   return nullptr;
}

/* a function of the pipeline that judges what a ray meets */
struct Judge {
   Function *f;
   unsigned number; /* in tables */
   enum { TRIANGLE, BOX, CURVE } kind;
   bool instancing;
   int64_t payload; /* bytes; -1: it takes none */
   const MDNode *args, *results;
};

const MDNode *
intersection_node(Module &m, StringRef name)
{
   NamedMDNode *all = m.getNamedMetadata("air.intersection");
   for (unsigned i = 0; all && i < all->getNumOperands(); i++) {
      const MDNode *n = all->getOperand(i);
      auto *v = n->getNumOperands() >= 4 ? dyn_cast_or_null<ValueAsMetadata>(n->getOperand(0)) : nullptr;
      if (v && v->getValue()->getName() == name)
         return n;
   }
   return nullptr;
}

/* the linked functions that are intersection functions, brought into the module */
bool
find_judges(Module &m, const void *air, size_t air_size, const struct mf_air_linked_function *linked, unsigned count,
            std::vector<Judge> &out, std::string &why)
{
   for (unsigned i = 0; i < count; i++) {
      if (!linked[i].name || !linked[i].bitcode)
         continue;
      std::string name = linked[i].name;
      /* mostly it's in the kernel's own library, which can be large */
      const bool here = linked[i].size == air_size && !memcmp(linked[i].bitcode, air, air_size);
      if (!here) {
         auto mb = MemoryBuffer::getMemBuffer(StringRef((const char *)linked[i].bitcode, linked[i].size), "", false);
         Expected<std::unique_ptr<Module>> l = parseBitcodeFile(*mb, m.getContext());
         if (!l) {
            consumeError(l.takeError());
            why = name + ": bitcode does not parse";
            return false;
         }
         if (!intersection_node(**l, name))
            continue; /* a visible function */
         Function *def = (*l)->getFunction(name);
         if (!def || def->isDeclaration()) {
            why = name + ": no definition in its library";
            return false;
         }
         for (Function &f : **l)
            if (&f != def && !f.isDeclaration())
               f.setLinkage(GlobalValue::InternalLinkage);
         def->setName("air2nir.judge." + std::to_string(i) + "." + name);
         name = def->getName().str();
         if (Linker::linkModules(m, std::move(*l))) {
            why = name + ": modules do not link";
            return false;
         }
      }
      const MDNode *n = intersection_node(m, name);
      if (!n)
         continue;
      Judge j = {};
      j.f = m.getFunction(name);
      j.number = i + 1;
      j.results = dyn_cast_or_null<MDNode>(n->getOperand(1));
      j.args = dyn_cast_or_null<MDNode>(n->getOperand(2));
      const StringRef kind = text(n->getOperand(3));
      j.kind = kind == "air.curve" ? Judge::CURVE : kind == "air.bounding_box" ? Judge::BOX : Judge::TRIANGLE;
      for (unsigned k = 4; k < n->getNumOperands(); k++) {
         const StringRef tag = text(n->getOperand(k));
         j.instancing |= tag == "air.instancing";
         if (tag == "air.primitive_motion" || tag == "air.instance_motion") {
            why = name + ": motion isn't supported";
            return false;
         }
      }
      if (!j.f || !j.results || !j.args) {
         why = name + ": can't read what it takes and gives";
         return false;
      }
      j.payload = -1;
      for (const MDOperand &a : j.args->operands())
         if (auto *an = dyn_cast_or_null<MDNode>(a); an && an->getNumOperands() > 1 && text(an->getOperand(1)) == "air.payload")
            j.payload = number(after(an, "air.arg_type_size"), -1);
      out.push_back(j);
   }
   return true;
}

/* ---- the walk, as LLVM text ---- */
struct Text {
   std::string s;
   __attribute__((format(printf, 2, 3))) void operator()(const char *format, ...)
   {
      char line[2048];
      va_list ap;
      va_start(ap, format);
      vsnprintf(line, sizeof line, format, ap);
      va_end(ap);
      s += line;
      s += '\n';
   }
};

std::string
type_name(const Type *t)
{
   std::string s;
   raw_string_ostream o(s);
   t->print(o, false, true);
   return s;
}

/* the structs with names that a type uses, defined for the text */
void
define_types(Type *t, std::vector<Type *> &seen, std::string &s)
{
   for (Type *e : t->subtypes())
      define_types(e, seen, s);
   auto *st = dyn_cast<StructType>(t);
   if (!st || st->isLiteral() || is_contained(seen, t))
      return;
   seen.push_back(t);
   s += type_name(t) + " = type " + (st->isPacked() ? "<{ " : "{ ");
   for (unsigned i = 0; i < st->getNumElements(); i++)
      s += (i ? ", " : "") + type_name(st->getElementType(i));
   s += st->isPacked() ? " }>\n" : " }\n";
}

/* What a call of an intersection function gets for one of its arguments: a value of the walk */
bool
argument(Text &t, const Judge &j, const MDNode *a, unsigned id, std::string &value, std::string &why)
{
   const StringRef kind = a->getNumOperands() > 1 ? text(a->getOperand(1)) : StringRef();
   const int64_t at = a->getNumOperands() ? number(a->getOperand(0), -1) : -1;
   if (at < 0 || at >= (int64_t)j.f->arg_size()) {
      why = "can't read its arguments";
      return false;
   }
   Type *ty = j.f->getArg((unsigned)at)->getType();
   const std::string tn = type_name(ty);
   if (after(a, "air.arg_unused") || (a->getNumOperands() && text(a->getOperand(a->getNumOperands() - 1)) == "air.arg_unused")) {
      value = "undef";
      return true;
   }
   static const struct { const char *kind, *type, *value; } known[] = {
      {"air.primitive_id", "i32", "%c.prim"}, {"air.geometry_id", "i32", "%c.geom"}, {"air.instance_id", "i32", "%c.inst"},
      {"air.user_instance_id", "i32", "%c.user"}, {"air.distance", "float", "%c.t"}, {"air.min_distance", "float", "%tmin"},
      {"air.max_distance", "float", "%now.t"}, {"air.world_space_origin", "<3 x float>", "%o"},
      {"air.world_space_direction", "<3 x float>", "%d"}, {"air.origin", "<3 x float>", "%object.o"},
      {"air.direction", "<3 x float>", "%object.d"}, {"air.barycentric_coord", "<2 x float>", "%c.uv"},
      {"air.front_facing", "i1", "%c.front"}, {"air.opaque_primitive", "i1", "%c.opaque"}, {"air.payload", "ptr", "%payload"},
   };
   for (const auto &k : known) {
      if (kind != k.kind)
         continue;
      value = k.value;
      if (tn == k.type)
         return true;
      if (!strcmp(k.type, "i32") && ty->isIntegerTy(16)) {
         t("  %%f%u.a%d = trunc i32 %s to i16", j.number, (int)at, k.value);
         value = "%f" + std::to_string(j.number) + ".a" + std::to_string(at);
         return true;
      }
      why = kind.str() + " as " + tn;
      return false;
   }
   if (kind == "air.buffer" || kind == "air.indirect_buffer") {
      const int64_t slot = number(after(a, "air.location_index"), -1);
      if (slot >= 0 && slot < (int64_t)WF_RAYS_TABLE_BUFFERS && ty->isPointerTy()) {
         value = "%f" + std::to_string(j.number) + ".a" + std::to_string(at);
         t("  %s.at = getelementptr inbounds i8, ptr addrspace(1) %%table, i64 %d", value.c_str(), (int)slot * 8);
         t("  %s = load %s, ptr addrspace(1) %s.at, align 8", value.c_str(), tn.c_str(), value.c_str());
         return true;
      }
   }
   (void)id;
   why = "an argument of the kind " + kind.str();
   return false;
}

/* Calls the judge if the ray met what it's for. It leaves %ok.N (counts), %on.N (go on) and %t.N (the distance). */
bool
call_judge(Text &t, const Judge &j, std::string &why)
{
   const unsigned n = j.number;
   std::vector<std::string> args(j.f->arg_size(), "undef");
   t("judge.%u:", n);
   for (const MDOperand &a : j.args->operands()) {
      auto *an = dyn_cast_or_null<MDNode>(a);
      std::string value;
      if (!an || !argument(t, j, an, n, value, why))
         return false;
      args[(size_t)number(an->getOperand(0), 0)] = value;
   }
   const std::string rt = type_name(j.f->getReturnType());
   std::string call = "  %r" + std::to_string(n) + " = call " + rt + " @\"" + j.f->getName().str() + "\"(";
   for (size_t i = 0; i < args.size(); i++)
      call += (i ? ", " : "") + type_name(j.f->getArg((unsigned)i)->getType()) + " " + args[i];
   t.s += call + ")\n";
   std::string ok = "true", on = "true", dist = "%c.t";
   for (unsigned i = 0; i < j.results->getNumOperands(); i++) {
      auto *rn = dyn_cast_or_null<MDNode>(j.results->getOperand(i));
      const StringRef what = rn && rn->getNumOperands() ? text(rn->getOperand(0)) : StringRef();
      Type *ty = j.f->getReturnType();
      std::string v = "%r" + std::to_string(n);
      if (auto *st = dyn_cast<StructType>(ty)) {
         if (i >= st->getNumElements())
            break;
         ty = st->getElementType(i);
         t("  %%r%u.%u = extractvalue %s %%r%u, %u", n, i, rt.c_str(), n, i);
         v += "." + std::to_string(i);
      }
      if (what == "air.distance" && ty->isFloatTy()) {
         dist = v;
         continue;
      }
      if (!ty->isIntegerTy() || (what != "air.accept_intersection" && what != "air.continue_search")) {
         why = "a result of the kind " + what.str();
         return false;
      }
      if (!ty->isIntegerTy(1)) {
         t("  %s.b = icmp ne %s %s, 0", v.c_str(), type_name(ty).c_str(), v.c_str());
         v += ".b";
      }
      (what == "air.accept_intersection" ? ok : on) = v;
   }
   t("  store i1 %s, ptr %%v.ok", ok.c_str());
   t("  store i1 %s, ptr %%v.on", on.c_str());
   t("  store float %s, ptr %%v.t", dist.c_str());
   t("  br label %%judged");
   return true;
}

#include "air_rays_amd.h"

const char BASE[] = "{ i32, float, i32, i32, ptr addrspace(1)";

/* the function that takes the place of `callee` for payloads of `payload` bytes */
bool
write_walk(Text &t, const Function &callee, const std::string &name, const std::vector<Judge> &judges, std::string &why)
{
   const StringRef cn = callee.getName();
   const bool instancing = cn.contains(".instancing"), triangle_data = cn.contains(".triangle_data"),
              curve_data = cn.contains(".curve_data"), world = cn.contains(".world_space_data"), wide = cn.contains(".extended_limits");
   (void)wide; /* the limits here are the same with and without */
   SmallVector<StringRef, 8> tags;
   cn.substr(strlen("air.intersect")).split(tags, '.', -1, false);
   for (StringRef tag : tags)
      if (tag != "instancing" && tag != "triangle_data" && tag != "curve_data" && tag != "world_space_data" && tag != "extended_limits") {
         why = "an intersector with " + tag.str() + " isn't supported";
         return false;
      }
   const std::string rt = type_name(callee.getReturnType());
   /* origin, direction, min, max, structure, [mask], table, payload, its size, winding, cull mode, geometry cull mode, opacity
    * cull mode, forced opacity, geometry types, two that are -1, 0, any, [one that is false] */
   std::string args = "<3 x float> %o, <3 x float> %d, float %tmin, float %tmax, ptr addrspace(1) %as, ";
   args += instancing ? "i32 %mask, " : "";
   args += "ptr addrspace(1) %table, ptr %payload, i64 %payload.size, i32 %winding, i32 %cull, i32 %geometry.cull, "
           "i32 %opacity.cull, i32 %forced, i32 %types, i32 %x0, i32 %x1, i32 %x2, i1 %any";
   args += instancing ? ", i1 %x3" : "";
   const unsigned expected = instancing ? 20 : 18;
   if (callee.arg_size() != expected || rt.compare(0, sizeof BASE - 1, BASE)) {
      why = cn.str() + ": not in the form known";
      return false;
   }
   t("define internal %s @\"%s\"(%s) alwaysinline {", rt.c_str(), name.c_str(), args.c_str());
   t("start:");
   for (const char *v : {"at0", "at1", "at2"})
      t("  %%v.%s = alloca <4 x i32>", v);
   for (const char *v : {"type", "prim", "geom", "inst", "user", "asked"})
      t("  %%v.%s = alloca i32", v);
   for (const char *v : {"best", "t"})
      t("  %%v.%s = alloca float", v);
   for (const char *v : {"front", "ok", "on"})
      t("  %%v.%s = alloca i1", v);
   t("  %%v.uv = alloca <2 x float>");
   for (const char *v : {"type", "prim", "geom", "inst", "user", "asked"})
      t("  store i32 0, ptr %%v.%s", v);
   t("  store i1 false, ptr %%v.front");
   t("  store <2 x float> zeroinitializer, ptr %%v.uv");
   t("  store float %%tmax, ptr %%v.best");
   if (g_amd)
      amd_slots(t);
   for (const char *v : {"at1", "at2"})
      t("  store <4 x i32> zeroinitializer, ptr %%v.%s", v);
   t("  store <4 x i32> zeroinitializer, ptr %%v.at0");
   t("  %%as.n = ptrtoint ptr addrspace(1) %%as to i64");
   t("  %%as.none = icmp eq i64 %%as.n, 0");
   t("  %%table.n = ptrtoint ptr addrspace(1) %%table to i64");
   t("  %%table.none = icmp eq i64 %%table.n, 0");
   t("  br i1 %%as.none, label %%over, label %%set");

   if (g_amd) {
      amd_walk(t, instancing);
   } else {
   t("set:");
   t("  %%root = load <2 x i32>, ptr addrspace(1) %%as, align 8");
   t("  %%records.at = getelementptr inbounds i8, ptr addrspace(1) %%as, i64 %d", (int)offsetof(struct wf_rays_head, records));
   t("  %%records = load ptr addrspace(1), ptr addrspace(1) %%records.at, align 8");
   t("  %%flags.at = getelementptr inbounds i8, ptr addrspace(1) %%as, i64 %d", (int)offsetof(struct wf_rays_head, flags));
   t("  %%flags = load i32, ptr addrspace(1) %%flags.at, align 4");
   t("  %%first.at0 = shufflevector <2 x i32> %%root, <2 x i32> zeroinitializer, <4 x i32> <i32 0, i32 1, i32 2, i32 3>");
   t("  store <4 x i32> %%first.at0, ptr %%v.at0");
   if (instancing) {
      /* the ray's mask in the cores' 8 bits: rays_nvidia.h */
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
   /* The cores settle it alone if nobody wants to judge a triangle: their answer is then the nearest one, or any */
   t("  %%all.f = and i32 %%flags, %u", WF_RAYS_ALL_OPAQUE);
   t("  %%all.opaque = icmp ne i32 %%all.f, 0");
   t("  %%forced.no = icmp eq i32 %%forced, 0");
   t("  %%forced.opaque = icmp eq i32 %%forced, 1");
   t("  %%opaque.default = and i1 %%forced.no, %%all.opaque");
   t("  %%opaque.all = or i1 %%forced.opaque, %%opaque.default");
   t("  %%settings.0 = or i32 %%cull, %%geometry.cull");
   t("  %%settings.1 = or i32 %%settings.0, %%opacity.cull");
   t("  %%settings.no = icmp eq i32 %%settings.1, 0");
   t("  %%mixed.no = xor i1 %%mixed, true");
   t("  %%boxes.f = and i32 %%flags, %u", WF_RAYS_HAS_BOXES);
   t("  %%boxes.no = icmp eq i32 %%boxes.f, 0");
   t("  %%opaque.tri = and i1 %%opaque.all, %%boxes.no");
   t("  %%plain.0 = and i1 %%opaque.tri, %%settings.no");
   t("  %%plain = and i1 %%plain.0, %%mixed.no");
   t("  %%how = select i1 %%plain, i32 32, i32 2");
   t("  %%ends.first = and i1 %%plain, %%any");
   t("  %%ends = select i1 %%ends.first, i32 128, i32 0");
   t("  %%mask.high = shl i32 %%mask8, 24");
   t("  %%mask.mid = shl i32 %%mask8, 16");
   t("  %%control = or i32 %%mask.high, %%ends");
   t("  %%c0.x = or i32 %%control, %u", 0x00030207u);
   t("  %%c0.y = or i32 %%how, %u", 0x50455400u);
   t("  %%c8.x = or i32 %%control, %u", 0x00030407u);
   t("  %%c8.y = or i32 %%how, %u", 0x50400400u);
   for (const char *c : {"c0", "c8"}) {
      t("  %%%s.1 = insertelement <4 x i32> zeroinitializer, i32 %%%s.x, i32 0", c, c);
      t("  %%%s.2 = insertelement <4 x i32> %%%s.1, i32 %%%s.y, i32 1", c, c, c);
      t("  %%%s.w = insertelement <4 x i32> %%%s.2, i32 %%mask.mid, i32 2", c, c);
   }
   for (const char *v : {"o", "d"})
      t("  %%%s.i = bitcast <3 x float> %%%s to <3 x i32>\n"
        "  %%%s.4 = shufflevector <3 x i32> %%%s.i, <3 x i32> undef, <4 x i32> <i32 0, i32 1, i32 2, i32 3>", v, v, v, v);
   t("  %%tmin.i = bitcast float %%tmin to i32");
   t("  %%s4 = insertelement <4 x i32> %%o.4, i32 %%tmin.i, i32 3");
   t("  %%root.hi = extractelement <2 x i32> %%root, i32 1");
   t("  %%root.none = icmp eq i32 %%root.hi, 0"); /* not built */
   t("  %%nothing = or i1 %%unseen, %%root.none");
   t("  br i1 %%nothing, label %%over, label %%ask");

   /* one session. Each goes on where the last one stopped; the ray is as long as to the nearest hit that counts */
   t("ask:");
   t("  %%now.t = load float, ptr %%v.best");
   t("  %%now.i = bitcast float %%now.t to i32");
   t("  %%s5 = insertelement <4 x i32> %%d.4, i32 %%now.i, i32 3");
   for (const char *v : {"at0", "at1", "at2"})
      t("  %%%s = load <4 x i32>, ptr %%v.%s", v, v);
   t("  %%asked = load i32, ptr %%v.asked");
   t("  %%first = icmp eq i32 %%asked, 0");
   const char *session = "{ <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32> }";
   t("  %%a = call %s @%s(<4 x i32> %%c0.w, <4 x i32> %%s4, <4 x i32> %%s5, <4 x i32> %%c8.w, <4 x i32> %%at0, <4 x i32> %%at1, "
     "<4 x i32> %%at2, i1 %%first)", session, MF_AIR_RAY_SESSION);
   const char *answers[] = {"to0", "to1", "to2", "place", "hit"};
   for (unsigned i = 0; i < 5; i++)
      t("  %%%s = extractvalue %s %%a, %u", answers[i], session, i);
   for (unsigned i = 0; i < 3; i++)
      t("  store <4 x i32> %%to%u, ptr %%v.at%u", i, i);
   t("  %%asked.1 = add i32 %%asked, 1");
   t("  store i32 %%asked.1, ptr %%v.asked");
   for (unsigned i = 0; i < 4; i++)
      t("  %%hit%u = extractelement <4 x i32> %%hit, i32 %u", i, i);
   for (unsigned i = 0; i < 2; i++)
      t("  %%to0.%u = extractelement <4 x i32> %%to0, i32 %u", i, i);
   /* done, or the sign for "nothing" with nothing to go on with. And an end for a ray that the cores answer for ever, which
    * would hang the card */
   t("  %%what = lshr i32 %%hit3, 25");
   t("  %%done.0 = icmp eq i32 %%what, 112");
   t("  %%none.0 = icmp eq i32 %%hit3, -1");
   t("  %%none.1 = icmp eq i32 %%to0.1, 0");
   t("  %%done.1 = and i1 %%none.0, %%none.1");
   t("  %%done.2 = icmp ugt i32 %%asked, 65535");
   t("  %%done.3 = or i1 %%done.0, %%done.1");
   t("  %%done = or i1 %%done.3, %%done.2");
   t("  br i1 %%done, label %%over, label %%met");
   t("met:");
   t("  %%tri.0 = icmp ult i32 %%what, 64");
   t("  %%tri.1 = icmp eq i32 %%what, 81");
   t("  %%tri = or i1 %%tri.0, %%tri.1");
   t("  %%box.0 = icmp eq i32 %%what, 80");
   t("  %%box.1 = and i32 %%hit3, 63");
   t("  %%box.2 = icmp ne i32 %%box.1, 0");
   t("  %%box = and i1 %%box.0, %%box.2");
   t("  %%something = or i1 %%tri, %%box");
   t("  br i1 %%something, label %%which, label %%ask");

   }
   /* what it is */
   t("which:");
   t("  %%place1 = extractelement <4 x i32> %%place, i32 1");
   t("  %%c.inst = add i32 %%place1, -1");
   t("  %%c.inst.w = zext i32 %%c.inst to i64");
   t("  %%record = getelementptr inbounds [%u x i8], ptr addrspace(1) %%records, i64 %%c.inst.w", (unsigned)sizeof(struct wf_rays_record));
   t("  %%record.0 = load <4 x i32>, ptr addrspace(1) %%record, align 16");
   t("  %%c.user = extractelement <4 x i32> %%record.0, i32 0");
   t("  %%c.offset.0 = extractelement <4 x i32> %%record.0, i32 1");
   t("  %%c.mask = extractelement <4 x i32> %%record.0, i32 2");
   t("  %%c.flags = extractelement <4 x i32> %%record.0, i32 3");
   t("  %%record.1.at = getelementptr inbounds i8, ptr addrspace(1) %%record, i64 %d", (int)offsetof(struct wf_rays_record, geometry_count));
   t("  %%record.1 = load <2 x i32>, ptr addrspace(1) %%record.1.at, align 8");
   t("  %%c.count = extractelement <2 x i32> %%record.1, i32 0");
   t("  %%c.gflags.0 = extractelement <2 x i32> %%record.1, i32 1");
   t("  br i1 %%tri, label %%is.tri, label %%is.box");
   t("is.tri:");
   t("  %%tri.prim = and i32 %%hit0, 268435455");
   t("  %%tri.t.i = and i32 %%hit1, 2147483647");
   t("  %%tri.t = bitcast i32 %%tri.t.i to float");
   t("  %%tri.u.i = and i32 %%hit2, 2147483647");
   t("  %%tri.u = bitcast i32 %%tri.u.i to float");
   t("  %%tri.v = bitcast i32 %%hit3 to float");
   t("  %%tri.uv.0 = insertelement <2 x float> undef, float %%tri.u, i32 0");
   t("  %%tri.uv = insertelement <2 x float> %%tri.uv.0, float %%tri.v, i32 1");
   t("  %%tri.front = icmp sge i32 %%hit2, 0");
   t("  br label %%sort");
   t("is.box:");
   if (g_amd) {
      t("  %%box.prim = and i32 %%hit0, -1");
   } else { /* where in its list, in units of eight bytes */
   t("  %%box.lo = zext i32 %%hit0 to i64");
   t("  %%box.hi.0 = and i32 %%hit1, 16383");
   t("  %%box.hi = zext i32 %%box.hi.0 to i64");
   t("  %%box.hi.s = shl i64 %%box.hi, 32");
   t("  %%box.n = or i64 %%box.hi.s, %%box.lo");
   t("  %%box.at.n = shl i64 %%box.n, 3");
   t("  %%box.at = inttoptr i64 %%box.at.n to ptr addrspace(1)");
   t("  %%box.prim = load i32, ptr addrspace(1) %%box.at, align 8");
   }
   t("  br label %%sort");
   t("sort:");
   t("  %%flat = phi i32 [ %%tri.prim, %%is.tri ], [ %%box.prim, %%is.box ]");
   t("  %%c.t = phi float [ %%tri.t, %%is.tri ], [ %%now.t, %%is.box ]");
   t("  %%c.uv = phi <2 x float> [ %%tri.uv, %%is.tri ], [ zeroinitializer, %%is.box ]");
   t("  %%c.front.0 = phi i1 [ %%tri.front, %%is.tri ], [ false, %%is.box ]");
   t("  %%c.many = icmp ugt i32 %%c.count, 1");
   t("  br i1 %%c.many, label %%geometries, label %%sorted");
   /* the last geometry that starts at or before it */
   t("geometries:");
   t("  %%list.at = getelementptr inbounds i8, ptr addrspace(1) %%record, i64 %d", (int)offsetof(struct wf_rays_record, geometries));
   t("  %%list = load ptr addrspace(1), ptr addrspace(1) %%list.at, align 8");
   t("  br label %%look");
   t("look:");
   t("  %%lo = phi i32 [ 0, %%geometries ], [ %%lo.1, %%look ]");
   t("  %%hi = phi i32 [ %%c.count, %%geometries ], [ %%hi.1, %%look ]");
   t("  %%mid.0 = add i32 %%lo, %%hi");
   t("  %%mid = lshr i32 %%mid.0, 1");
   t("  %%mid.w = zext i32 %%mid to i64");
   t("  %%mid.at = getelementptr inbounds [%u x i8], ptr addrspace(1) %%list, i64 %%mid.w", (unsigned)sizeof(struct wf_rays_geometry));
   t("  %%mid.first = load i32, ptr addrspace(1) %%mid.at, align 16");
   t("  %%mid.below = icmp ule i32 %%mid.first, %%flat");
   t("  %%lo.1 = select i1 %%mid.below, i32 %%mid, i32 %%lo");
   t("  %%hi.1 = select i1 %%mid.below, i32 %%hi, i32 %%mid");
   t("  %%wide = sub i32 %%hi.1, %%lo.1");
   t("  %%more = icmp ugt i32 %%wide, 1");
   t("  br i1 %%more, label %%look, label %%found");
   t("found:");
   t("  %%g.w = zext i32 %%lo.1 to i64");
   t("  %%g.at = getelementptr inbounds [%u x i8], ptr addrspace(1) %%list, i64 %%g.w", (unsigned)sizeof(struct wf_rays_geometry));
   t("  %%g = load <4 x i32>, ptr addrspace(1) %%g.at, align 16");
   for (unsigned i = 0; i < 3; i++)
      t("  %%g%u = extractelement <4 x i32> %%g, i32 %u", i, i);
   t("  %%g.prim = sub i32 %%flat, %%g0");
   t("  %%g.offset = add i32 %%c.offset.0, %%g1");
   t("  br label %%sorted");
   t("sorted:");
   t("  %%c.prim = phi i32 [ %%flat, %%sort ], [ %%g.prim, %%found ]");
   t("  %%c.geom = phi i32 [ 0, %%sort ], [ %%lo.1, %%found ]");
   t("  %%c.offset = phi i32 [ %%c.offset.0, %%sort ], [ %%g.offset, %%found ]");
   t("  %%c.gflags = phi i32 [ %%c.gflags.0, %%sort ], [ %%g2, %%found ]");
   /* whether it counts as opaque, and what the settings leave out */
   t("  %%i.ccw.f = and i32 %%c.flags, %u", WF_RAYS_FRONT_CCW);
   t("  %%i.ccw = icmp ne i32 %%i.ccw.f, 0");
   t("  %%r.ccw = icmp ne i32 %%winding, 0");
   t("  %%ccw = or i1 %%i.ccw, %%r.ccw");
   t("  %%c.front.1 = xor i1 %%c.front.0, %%ccw");
   t("  %%c.front = and i1 %%c.front.1, %%tri");
   t("  %%i.opaque.f = and i32 %%c.flags, %u", WF_RAYS_OPAQUE);
   t("  %%i.opaque = icmp ne i32 %%i.opaque.f, 0");
   t("  %%i.clear.f = and i32 %%c.flags, %u", WF_RAYS_NON_OPAQUE);
   t("  %%i.solid = icmp eq i32 %%i.clear.f, 0");
   t("  %%g.opaque.f = and i32 %%c.gflags, %u", WF_RAYS_GEOMETRY_OPAQUE);
   t("  %%g.opaque = icmp ne i32 %%g.opaque.f, 0");
   t("  %%opaque.0 = and i1 %%g.opaque, %%i.solid");
   t("  %%opaque.1 = or i1 %%i.opaque, %%opaque.0");
   t("  %%opaque.2 = and i1 %%forced.no, %%opaque.1");
   t("  %%c.opaque = or i1 %%opaque.2, %%forced.opaque");
   t("  %%o.cull = select i1 %%c.opaque, i32 1, i32 2");
   t("  %%out.0 = icmp eq i32 %%o.cull, %%opacity.cull");
   t("  %%g.bit = select i1 %%tri, i32 1, i32 2");
   t("  %%g.cull = and i32 %%g.bit, %%geometry.cull");
   t("  %%out.1 = icmp ne i32 %%g.cull, 0");
   t("  %%f.cull = select i1 %%c.front, i32 1, i32 2");
   t("  %%out.2a = icmp eq i32 %%f.cull, %%cull");
   t("  %%i.keep.f = and i32 %%c.flags, %u", WF_RAYS_NO_CULL);
   t("  %%i.keep = icmp eq i32 %%i.keep.f, 0");
   t("  %%out.2b = and i1 %%out.2a, %%i.keep");
   t("  %%out.2 = and i1 %%out.2b, %%tri");
   if (instancing) {
      t("  %%m.a = and i32 %%c.mask, %%mask");
      t("  %%m.b = icmp eq i32 %%m.a, 0");
      t("  %%out.3 = and i1 %%m.b, %%mixed");
   } else {
      t("  %%out.3 = and i1 false, false");
   }
   t("  %%out.a = or i1 %%out.0, %%out.1");
   t("  %%out.b = or i1 %%out.2, %%out.3");
   t("  %%out = or i1 %%out.a, %%out.b");
   t("  br i1 %%out, label %%ask, label %%judge");

   /* Opaque triangles count; everything else has a function, if there is a table. A box without one is never hit. */
   t("judge:");
   t("  store i1 %%tri, ptr %%v.ok");
   t("  store i1 true, ptr %%v.on");
   t("  store float %%c.t, ptr %%v.t");
   t("  %%sure = and i1 %%c.opaque, %%tri");
   t("  %%sure.1 = or i1 %%sure, %%table.none");
   std::vector<const Judge *> fit;
   bool object = false;
   for (const Judge &j : judges) {
      const size_t colon = name.rfind(':');
      const long long size = strtoll(name.c_str() + colon + 1, nullptr, 10);
      if (j.instancing != instancing || (j.payload >= 0 && j.payload != size))
         continue;
      if (j.kind == Judge::CURVE)
         continue; /* there are no curves in structures yet */
      fit.push_back(&j);
      for (const MDOperand &a : j.args->operands())
         if (auto *an = dyn_cast_or_null<MDNode>(a); an && an->getNumOperands() > 1)
            object |= text(an->getOperand(1)) == "air.origin" || text(an->getOperand(1)) == "air.direction";
   }
   if (fit.empty()) {
      t("  br label %%judged");
   } else {
      t("  br i1 %%sure.1, label %%judged, label %%ask.table");
      t("ask.table:");
      t("  %%entry.n = zext i32 %%c.offset to i64");
      t("  %%entries = getelementptr inbounds i8, ptr addrspace(1) %%table, i64 %u", WF_RAYS_TABLE_ENTRIES);
      t("  %%entry.at = getelementptr inbounds i32, ptr addrspace(1) %%entries, i64 %%entry.n");
      t("  %%entry = load i32, ptr addrspace(1) %%entry.at, align 4");
      if (object) { /* the ray in the object's space */
         t("  %%rows.at = getelementptr inbounds i8, ptr addrspace(1) %%record, i64 %d", (int)offsetof(struct wf_rays_record, to_object));
         for (unsigned r = 0; r < 3; r++) {
            t("  %%row%u.at = getelementptr inbounds <4 x float>, ptr addrspace(1) %%rows.at, i64 %u", r, r);
            t("  %%row%u = load <4 x float>, ptr addrspace(1) %%row%u.at, align 16", r, r);
         }
         for (const char *v : {"o", "d"}) {
            for (unsigned r = 0; r < 3; r++) {
               std::string last;
               for (unsigned k = 0; k < 3; k++) {
                  t("  %%m.%s%u%u = extractelement <4 x float> %%row%u, i32 %u", v, r, k, r, k);
                  t("  %%x.%s%u%u = extractelement <3 x float> %%%s, i32 %u", v, r, k, v, k);
                  t("  %%p.%s%u%u = fmul float %%m.%s%u%u, %%x.%s%u%u", v, r, k, v, r, k, v, r, k);
                  if (k)
                     t("  %%q.%s%u%u = fadd contract float %s, %%p.%s%u%u", v, r, k, last.c_str(), v, r, k);
                  last = std::string(k ? "%q." : "%p.") + v + std::to_string(r) + std::to_string(k);
               }
               if (*v == 'o') {
                  t("  %%m.o%u3 = extractelement <4 x float> %%row%u, i32 3", r, r);
                  t("  %%q.o%u3 = fadd float %s, %%m.o%u3", r, last.c_str(), r);
                  last = "%q.o" + std::to_string(r) + "3";
               }
               const std::string before = r ? std::string("%object.") + v + "." + std::to_string(r) : "undef";
               const std::string to = r == 2 ? std::string("%object.") + v : std::string("%object.") + v + "." + std::to_string(r + 1);
               t("  %s = insertelement <3 x float> %s, float %s, i32 %u", to.c_str(), before.c_str(), last.c_str(), r);
            }
         }
      }
      std::string sw = "  switch i32 %entry, label %judged [";
      for (const Judge *j : fit)
         sw += " i32 " + std::to_string(j->number) + ", label %judge." + std::to_string(j->number);
      t.s += sw + " ]\n";
      for (const Judge *j : fit)
         if (!call_judge(t, *j, why)) {
            why = j->f->getName().str() + ": " + why;
            return false;
         }
   }
   t("judged:");
   t("  %%ok = load i1, ptr %%v.ok");
   t("  %%on = load i1, ptr %%v.on");
   t("  %%j.t = load float, ptr %%v.t");
   t("  br i1 %%ok, label %%counts, label %%next");
   t("counts:");
   t("  %%kind = select i1 %%tri, i32 1, i32 2");
   t("  store i32 %%kind, ptr %%v.type");
   for (const char *v : {"prim", "geom", "inst", "user"})
      t("  store i32 %%c.%s, ptr %%v.%s", v, v);
   t("  store float %%j.t, ptr %%v.best");
   t("  store <2 x float> %%c.uv, ptr %%v.uv");
   t("  store i1 %%c.front, ptr %%v.front");
   t("  br i1 %%any, label %%over, label %%next");
   /* once the cores have settled a triangle alone there may be nothing to go on with: then that was the nearest */
   t("next:");
   t("  %%to0.any = or i32 %%to0.0, %%to0.1");
   t("  %%left = icmp ne i32 %%to0.any, 0");
   t("  %%again = and i1 %%on, %%left");
   t("  br i1 %%again, label %%ask, label %%over");

   t("over:");
   auto *st = cast<StructType>(callee.getReturnType());
   unsigned at = 0;
   std::string last = "undef";
   const auto put = [&](const char *type, const char *value) {
      if (at >= st->getNumElements() || type_name(st->getElementType(at)) != type)
         return false;
      t("  %%z%u = insertvalue %s %s, %s %s, %u", at, rt.c_str(), last.c_str(), type, value, at);
      last = "%z" + std::to_string(at++);
      return true;
   };
   for (const char *v : {"type", "prim", "geom", "inst", "user"})
      t("  %%e.%s = load i32, ptr %%v.%s", v, v);
   t("  %%e.best = load float, ptr %%v.best");
   t("  %%e.none = icmp eq i32 %%e.type, 0");
   t("  %%e.t = select i1 %%e.none, float 0x7FF0000000000000, float %%e.best"); /* as on an Apple GPU */
   t("  %%e.uv = load <2 x float>, ptr %%v.uv");
   t("  %%e.front = load i1, ptr %%v.front");
   /* the data of the primitive, and the transforms; they cost nothing when the kernel doesn't use them */
   t("  %%w.met = icmp ne i32 %%e.type, 0");
   t("  br i1 %%w.met, label %%more.about, label %%give");
   t("more.about:");
   t("  %%w.inst = zext i32 %%e.inst to i64");
   t("  %%w.records.at = getelementptr inbounds i8, ptr addrspace(1) %%as, i64 %d", (int)offsetof(struct wf_rays_head, records));
   t("  %%w.records = load ptr addrspace(1), ptr addrspace(1) %%w.records.at, align 8");
   t("  %%w.record = getelementptr inbounds [%u x i8], ptr addrspace(1) %%w.records, i64 %%w.inst", (unsigned)sizeof(struct wf_rays_record));
   t("  %%w.list.at = getelementptr inbounds i8, ptr addrspace(1) %%w.record, i64 %d", (int)offsetof(struct wf_rays_record, geometries));
   t("  %%w.list = load ptr addrspace(1), ptr addrspace(1) %%w.list.at, align 8");
   t("  %%w.geom = zext i32 %%e.geom to i64");
   t("  %%w.g = getelementptr inbounds [%u x i8], ptr addrspace(1) %%w.list, i64 %%w.geom", (unsigned)sizeof(struct wf_rays_geometry));
   t("  %%w.stride.at = getelementptr inbounds i8, ptr addrspace(1) %%w.g, i64 %d", (int)offsetof(struct wf_rays_geometry, data_stride));
   t("  %%w.stride = load i32, ptr addrspace(1) %%w.stride.at, align 4");
   t("  %%w.data.at = getelementptr inbounds i8, ptr addrspace(1) %%w.g, i64 %d", (int)offsetof(struct wf_rays_geometry, data));
   t("  %%w.data = load ptr addrspace(1), ptr addrspace(1) %%w.data.at, align 8");
   t("  %%w.off = mul i32 %%w.stride, %%e.prim");
   t("  %%w.off.w = zext i32 %%w.off to i64");
   t("  %%w.prim = getelementptr inbounds i8, ptr addrspace(1) %%w.data, i64 %%w.off.w");
   if (world)
      for (unsigned m = 0; m < 2; m++) {
         const size_t where = m ? offsetof(struct wf_rays_record, to_world) : offsetof(struct wf_rays_record, to_object);
         for (unsigned r = 0; r < 3; r++) {
            t("  %%w%u%u.at = getelementptr inbounds i8, ptr addrspace(1) %%w.record, i64 %u", m, r, (unsigned)where + 16 * r);
            t("  %%w%u%u = load <4 x float>, ptr addrspace(1) %%w%u%u.at, align 16", m, r, m, r);
         }
         for (unsigned k = 0; k < 4; k++) {
            t("  %%w%u.%u.a = shufflevector <4 x float> %%w%u0, <4 x float> %%w%u1, <3 x i32> <i32 %u, i32 %u, i32 undef>", m, k, m, m, k, k + 4);
            t("  %%w%u.%u.z = extractelement <4 x float> %%w%u2, i32 %u", m, k, m, k);
            t("  %%w%u.%u = insertelement <3 x float> %%w%u.%u.a, float %%w%u.%u.z, i32 2", m, k, m, k, m, k);
         }
      }
   t("  br label %%give");
   t("give:");
   t("  %%e.data = phi ptr addrspace(1) [ null, %%over ], [ %%w.prim, %%more.about ]");
   for (unsigned m = 0; m < 2 && world; m++)
      for (unsigned k = 0; k < 4; k++)
         t("  %%column%u%u = phi <3 x float> [ zeroinitializer, %%over ], [ %%w%u.%u, %%more.about ]", m, k, m, k);
   bool good = put("i32", "%e.type") && put("float", "%e.t") && put("i32", "%e.prim") && put("i32", "%e.geom") &&
               put("ptr addrspace(1)", "%e.data");
   if (instancing)
      good = good && put("i32", "%e.inst") && put("i32", "%e.user");
   if (triangle_data)
      good = good && put("<2 x float>", "%e.uv") && put("i1", "%e.front");
   if (curve_data)
      good = good && put("float", "0.0");
   if (world) /* columns of both transforms */
      for (unsigned m = 0; m < 2; m++)
         for (unsigned k = 0; k < 4; k++)
            good = good && put("<3 x float>", ("%column" + std::to_string(m) + std::to_string(k)).c_str());
   if (!good || at != st->getNumElements()) {
      why = cn.str() + ": a result that isn't supported";
      return false;
   }
   t("  ret %s %s", rt.c_str(), last.c_str());
   t("}");
   return true;
}

} // namespace

bool
mf_air_rays(LLVMModuleRef mod, const void *air, size_t air_size, const struct mf_air_linked_function *linked,
            unsigned linked_count, char *err, size_t err_size)
{
   Module &m = *unwrap(mod);
   /* a table of no functions, and how many instances there are */
   for (Function &f : make_early_inc_range(m)) {
      const bool none = f.getName() == "air.get_null_intersection_function_table";
      if (!none && f.getName() != "air.get_instance_count_instance_acceleration_structure")
         continue;
      for (User *u : make_early_inc_range(f.users()))
         if (auto *call = dyn_cast<CallInst>(u)) {
            IRBuilder<> b(call);
            Value *v = none ? (Value *)Constant::getNullValue(call->getType())
                            : b.CreateLoad(call->getType(), b.CreateConstGEP1_64(b.getInt8Ty(), call->getArgOperand(0),
                                                                                 offsetof(struct wf_rays_head, count)));
            call->replaceAllUsesWith(v);
            call->eraseFromParent();
         }
   }
   std::vector<Function *> callees;
   for (Function &f : m)
      if (f.isDeclaration() && !f.use_empty() && f.getName().starts_with("air.intersect."))
         callees.push_back(&f);
   if (Function *f = m.getFunction("air.intersect"); f && !f->use_empty())
      callees.push_back(f);
   if (callees.empty())
      return true;

   std::string why;
   std::vector<Judge> judges;
   const auto fail = [&]() {
      snprintf(err, err_size, "ray tracing: %s", why.c_str());
      return false;
   };
   if (!find_judges(m, air, air_size, linked, linked_count, judges, why))
      return fail();
   std::vector<std::string> names;
   for (const Judge &j : judges)
      names.push_back(j.f->getName().str());
   move_payloads(m);
   for (size_t i = 0; i < names.size(); ++i) /* they are new functions now */
      if (!(judges[i].f = m.getFunction(names[i]))) {
         why = names[i] + ": lost";
         return fail();
      }

   /* one walk for each kind of call and size of the payload */
   Text t;
   struct Change { CallInst *call; std::string to; };
   std::vector<Change> changes;
   std::vector<std::string> made;
   for (Function *f : callees) {
      const unsigned size_at = f->getName().contains(".instancing") ? 8 : 7;
      for (User *u : f->users()) {
         auto *call = dyn_cast<CallInst>(u);
         auto *size = call && call->arg_size() > size_at ? dyn_cast<ConstantInt>(call->getArgOperand(size_at)) : nullptr;
         if (!size) {
            why = f->getName().str() + ": not in the form known";
            return fail();
         }
         const std::string name = "air2nir.walk." + f->getName().str() + ":" + std::to_string(size->getZExtValue());
         if (!is_contained(made, name)) {
            if (!write_walk(t, *f, name, judges, why))
               return fail();
            made.push_back(name);
         }
         changes.push_back({call, name});
      }
   }
   std::string head = "target datalayout = \"" + m.getDataLayoutStr() + "\"\ntarget triple = \"" + m.getTargetTriple().str() + "\"\n";
   head += "declare { <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32> } @" MF_AIR_RAY_SESSION
           "(<4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, i1) convergent nounwind\n";
   head += "declare { <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32>, <4 x i32> } @" MF_AIR_RAY_NODE
           "(<4 x i32>, <4 x i32>, <4 x i32>, i32) convergent nounwind\n"
           "declare <4 x i32> @" MF_AIR_RAY_STACK "(i32, i32, <4 x i32>, <4 x i32>) convergent nounwind\n"
           "declare i32 @" MF_AIR_RAY_STACK_START "() convergent nounwind\n";
   std::vector<Type *> seen;
   for (const Judge &j : judges)
      define_types(j.f->getFunctionType(), seen, head);
   for (const Judge &j : judges) {
      head += "declare " + type_name(j.f->getReturnType()) + " @\"" + j.f->getName().str() + "\"(";
      for (const Argument &a : j.f->args())
         head += (a.getArgNo() ? ", " : "") + type_name(a.getType());
      head += ")\n";
      j.f->setLinkage(GlobalValue::ExternalLinkage); /* until the walks are linked to it */
   }
   for (size_t at = 0; (at = t.s.find("define internal", at)) != std::string::npos; at += 6)
      t.s.replace(at, strlen("define internal"), "define");
   SMDiagnostic wrong;
   std::unique_ptr<Module> walks = parseAssemblyString(head + t.s, wrong, m.getContext());
   if (!walks) {
      why = "line " + std::to_string(wrong.getLineNo()) + " of the walk: " + wrong.getMessage().str() + ": " + wrong.getLineContents().str();
      return fail();
   }
   if (Linker::linkModules(m, std::move(walks))) {
      why = "the walk does not link";
      return fail();
   }
   for (const Change &c : changes) {
      c.call->setCalledFunction(m.getFunction(c.to));
      c.call->setAttributes(AttributeList());
      c.call->setTailCall(false);
   }
   return true;
}

bool
mf_air_rays_amd(LLVMModuleRef mod, const void *air, size_t air_size, const struct mf_air_linked_function *linked,
                unsigned linked_count, char *err, size_t err_size)
{
   g_amd = true; /* a process has one kind of card */
   return mf_air_rays(mod, air, air_size, linked, linked_count, err, err_size);
}
