/* air2nir_passes.cpp - the LLVM clean-up pipeline air2nir runs on AIR before
 * translating it, built from the individual passes instead of PassBuilder.
 *
 * LLVMRunPasses() goes through PassBuilder, whose pass-name registry links
 * every LLVM transform (vectorisers, instrumentation, coroutines, ...): about
 * 50 MB of code per architecture. The Metal plug-in needs this pipeline at
 * pipeline-creation time, so it is spelled out here with only the passes it
 * uses, plus the analyses those passes query. Equivalent pipeline string:
 *
 *   globalopt,always-inline,cgscc(inline),
 *   function(SplitIndexedStructs,sroa,early-cse,instcombine<no-verify-fixpoint>,dse,lower-switch,simplifycfg,lower-switch)
 *
 * dse: a store that nothing reads, e.g. of a texture into a struct whose other
 * fields are written in a loop (so SROA keeps it in private memory), would
 * otherwise reach the translator, which has no texture values in memory.
 */
#include "llvm-c/Core.h"
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/AssumptionCache.h"
#include "llvm/Analysis/BasicAliasAnalysis.h"
#include "llvm/Analysis/BlockFrequencyInfo.h"
#include "llvm/Analysis/BranchProbabilityInfo.h"
#include "llvm/Analysis/CGSCCPassManager.h"
#include "llvm/Analysis/CallGraph.h"
#include "llvm/Analysis/CycleAnalysis.h"
#include "llvm/Analysis/DemandedBits.h"
#include "llvm/Analysis/GlobalsModRef.h"
#include "llvm/Analysis/InlineAdvisor.h"
#include "llvm/Analysis/LastRunTrackingAnalysis.h"
#include "llvm/Analysis/LazyCallGraph.h"
#include "llvm/Analysis/LazyValueInfo.h"
#include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/MemoryDependenceAnalysis.h"
#include "llvm/Analysis/MemorySSA.h"
#include "llvm/Analysis/OptimizationRemarkEmitter.h"
#include "llvm/Analysis/PhiValues.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScopedNoAliasAA.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/TargetTransformInfo.h"
#include "llvm/Analysis/TypeBasedAliasAnalysis.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PassInstrumentation.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/GetElementPtrTypeIterator.h"
#include "llvm/IR/PatternMatch.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Transforms/IPO/AlwaysInliner.h"
#include "llvm/Transforms/IPO/GlobalOpt.h"
#include "llvm/Transforms/IPO/Inliner.h"
#include "llvm/Transforms/InstCombine/InstCombine.h"
#include "llvm/Transforms/Scalar/DeadStoreElimination.h"
#include "llvm/Transforms/Scalar/EarlyCSE.h"
#include "llvm/Transforms/Scalar/LoopUnrollPass.h"
#include "llvm/Transforms/Scalar/SCCP.h"
#include "llvm/Transforms/Scalar/SROA.h"
#include "llvm/Transforms/Scalar/SimplifyCFG.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/LoopSimplify.h"
#include "llvm/Transforms/Utils/LowerSwitch.h"

using namespace llvm;

/* Metal compiles with fast math, and AIR carries it as LLVM's "fast" flags (ninf and nnan
 * among them) plus "no-infs-fp-math"/"no-nans-fp-math" function attributes. To LLVM those
 * promise that no value is ever an infinity or a NaN, and InstCombine relies on it:
 * QuartzCore's infinity guard on a half sum, (as_type<ushort>(t) & 0x7c00) == 0x7c00 ? -1 : ...,
 * becomes llvm.is.fpclass(t, inf|nan), which folds to false, so the guard disappears and V3D
 * writes the infinity (qcrp BcolXhfcu: inf, TimgBdfu: 1e30). Apple's GPU compiler does not
 * read fast math that way: it keeps such tests, and Apple's GPU draws -1 there
 * (tests/mfcs/hfb_capture.m, channel G). So the no-inf and no-NaN parts of fast math are
 * dropped before the passes run; the others (reassociation, contraction, reciprocals,
 * approximate functions, signed zeros) stay. (LLVMSetFastMathFlags can only add flags.) */
static void
keep_inf_nan_semantics(Module &m)
{
   for (Function &f : m) {
      f.removeFnAttr("no-infs-fp-math");
      f.removeFnAttr("no-nans-fp-math");
      for (Instruction &i : instructions(f)) {
         if (!isa<FPMathOperator>(i))
            continue;
         i.setHasNoInfs(false);
         i.setHasNoNaNs(false);
      }
   }
}

/* simdgroup_matrix kernels (ggml's mul_mm) keep their 8x8 tiles in small thread-memory arrays
 * (ma[4], mb[2], mc[8]) filled and consumed by constant-count loops that Apple's frontend leaves
 * rolled. air2nir can only keep such a tile as SSA, and read A rows / B columns lazily straight
 * from threadgroup memory instead of gathering them with lane shuffles, when the loads and the
 * multiply-accumulates are straight-line code over constant indices. So loops that contain
 * simdgroup_matrix calls and run a small constant number of times are marked for full unrolling
 * (any earlier loop metadata, such as unroll.disable, is replaced); the unroller then runs only on
 * marked loops, and SROA turns the arrays into values. Modules without simdgroup_matrix calls
 * (everything V3D runs) take none of this. */
static bool
is_matrix_call(const Instruction &i)
{
   const CallBase *cb = dyn_cast<CallBase>(&i);
   const Function *callee = cb ? cb->getCalledFunction() : nullptr;
   return callee && callee->getName().starts_with("air.simdgroup_matrix_");
}

static bool
module_uses_simdgroup_matrix(const Module &m)
{
   for (const Function &f : m)
      if (f.isDeclaration() && f.getName().starts_with("air.simdgroup_matrix_") && !f.use_empty())
         return true;
   return false;
}

/* MPS's AMD convolutions keep their sums in float[32][32][4][4][4] in thread memory (256 KiB per thread) and use a few
 * words of it, all at constant indices once the small loops around them are unrolled. Arrays larger than air2nir takes
 * (16 KiB) get that here, and SROA turns the words used into values. */
static const AllocaInst *
large_array(const Instruction &i)
{
   auto *gep = dyn_cast<GetElementPtrInst>(&i);
   auto *a = gep && !gep->hasAllConstantIndices() ? dyn_cast<AllocaInst>(getUnderlyingObject(gep)) : nullptr;
   if (!a)
      return nullptr;
   auto size = a->getAllocationSize(a->getDataLayout());
   return size && size->getFixedValue() > 16384 ? a : nullptr;
}

static bool
module_indexes_large_array(const Module &m)
{
   for (const Function &f : m)
      for (const Instruction &i : instructions(f))
         if (large_array(i))
            return true;
   return false;
}

static bool
wants_unrolling(const Instruction &i)
{
   return is_matrix_call(i) || large_array(i);
}

struct MarkMatrixLoopsForUnroll : PassInfoMixin<MarkMatrixLoopsForUnroll> {
   PreservedAnalyses run(Function &f, FunctionAnalysisManager &fam)
   {
      if (f.isDeclaration())
         return PreservedAnalyses::all();
      LoopInfo &li = fam.getResult<LoopAnalysis>(f);
      ScalarEvolution &se = fam.getResult<ScalarEvolutionAnalysis>(f);
      LLVMContext &ctx = f.getContext();
      for (Loop *l : li.getLoopsInPreorder()) {
         unsigned trips = se.getSmallConstantTripCount(l);
         if (trips == 0 || trips > 64)
            continue;
         bool has = false;
         for (BasicBlock *bb : l->blocks()) {
            for (Instruction &i : *bb)
               if (wants_unrolling(i)) {
                  has = true;
                  break;
               }
            if (has)
               break;
         }
         if (!has)
            continue;
         Metadata *ops[] = {nullptr, MDNode::get(ctx, MDString::get(ctx, "llvm.loop.unroll.full"))};
         MDNode *id = MDNode::getDistinct(ctx, ops);
         id->replaceOperandWith(0, id);
         l->setLoopID(id);
      }
      return PreservedAnalyses::all();
   }
};

/* air2nir keeps only lanes 0 and 1 of a <64 x T> simdgroup matrix (the thread's own elements).
 * Once the matrix arrays are SSA values, InstCombine merges thread_elements() writes into
 * shufflevectors that park a value in a higher lane of one <64 x T> and move it to lane 0 or 1
 * of another (shuffle <4 x float> %v to lane 3, then take lane 67 of that), which the vec2 view
 * loses. So every <64 x T> shufflevector is rebuilt here as two insertelements of the scalars
 * that end up in lanes 0 and 1, traced through the chain of shuffles and inserts; extracts of
 * such a lane get the traced scalar too. Must run after the last InstCombine (which would fold
 * the inserts back into shuffles). */
static bool
is_matrix_vec(Type *t)
{
   auto *vt = dyn_cast<FixedVectorType>(t);
   return vt && vt->getNumElements() == 64;
}

/* the scalar in lane i of v as (vector, lane) to extract from, or {nullptr} for poison */
struct LaneSrc { Value *vec; Value *scalar; unsigned lane; };

static LaneSrc
trace_lane(Value *v, unsigned i, unsigned depth)
{
   if (depth > 64)
      return {v, nullptr, i};
   if (auto *sv = dyn_cast<ShuffleVectorInst>(v)) {
      int m = sv->getMaskValue(i);
      if (m < 0)
         return {nullptr, nullptr, 0};
      unsigned n0 = cast<FixedVectorType>(sv->getOperand(0)->getType())->getNumElements();
      return (unsigned)m < n0 ? trace_lane(sv->getOperand(0), m, depth + 1)
                              : trace_lane(sv->getOperand(1), m - n0, depth + 1);
   }
   if (auto *ie = dyn_cast<InsertElementInst>(v)) {
      if (auto *ci = dyn_cast<ConstantInt>(ie->getOperand(2))) {
         if (ci->getZExtValue() == i)
            return {nullptr, ie->getOperand(1), 0};
         return trace_lane(ie->getOperand(0), i, depth + 1);
      }
      return {v, nullptr, i};
   }
   if (isa<PoisonValue>(v) || isa<UndefValue>(v))
      return {nullptr, nullptr, 0};
   if (auto *c = dyn_cast<Constant>(v))
      if (Constant *e = c->getAggregateElement(i))
         return {nullptr, e, 0};
   return {v, nullptr, i};
}

static Value *
materialize_lane(const LaneSrc &s, Type *elt, Instruction *before)
{
   if (s.scalar)
      return s.scalar;
   if (!s.vec)
      return PoisonValue::get(elt);
   /* lanes past 1 of an untraceable matrix are what air2nir drops anyway */
   if (is_matrix_vec(s.vec->getType()) && s.lane >= 2)
      return PoisonValue::get(elt);
   IRBuilder<> b(before);
   return b.CreateExtractElement(s.vec, b.getInt64(s.lane));
}

struct FoldMatrixLaneShuffles : PassInfoMixin<FoldMatrixLaneShuffles> {
   PreservedAnalyses run(Function &f, FunctionAnalysisManager &)
   {
      SmallVector<std::pair<Instruction *, Value *>, 64> repl;
      for (Instruction &i : instructions(f)) {
         if (auto *sv = dyn_cast<ShuffleVectorInst>(&i)) {
            if (!is_matrix_vec(sv->getType()))
               continue;
            Type *elt = cast<FixedVectorType>(sv->getType())->getElementType();
            Value *l0 = materialize_lane(trace_lane(sv, 0, 0), elt, sv);
            Value *l1 = materialize_lane(trace_lane(sv, 1, 0), elt, sv);
            IRBuilder<> b(sv);
            Value *n = b.CreateInsertElement(PoisonValue::get(sv->getType()), l0, b.getInt64(0));
            n = b.CreateInsertElement(n, l1, b.getInt64(1));
            repl.push_back({sv, n});
         } else if (auto *ee = dyn_cast<ExtractElementInst>(&i)) {
            auto *ci = dyn_cast<ConstantInt>(ee->getIndexOperand());
            if (!ci || !is_matrix_vec(ee->getVectorOperand()->getType()))
               continue;
            LaneSrc s = trace_lane(ee->getVectorOperand(), (unsigned)ci->getZExtValue(), 0);
            if (s.vec == ee->getVectorOperand())
               continue;
            repl.push_back({ee, materialize_lane(s, ee->getType(), ee)});
         }
      }
      if (repl.empty())
         return PreservedAnalyses::all();
      for (auto &r : repl)
         r.first->replaceAllUsesWith(r.second);
      for (auto &r : repl)
         if (r.first->use_empty())
            r.first->eraseFromParent();
      /* the shuffles feeding the removed ones */
      bool again = true;
      while (again) {
         again = false;
         for (Instruction &i : make_early_inc_range(instructions(f)))
            if ((isa<ShuffleVectorInst>(i) || isa<InsertElementInst>(i) || isa<ExtractElementInst>(i)) &&
                i.use_empty()) {
               i.eraseFromParent();
               again = true;
            }
      }
      return PreservedAnalyses::none();
   }
};

/* InstCombine narrows integers to widths that no shader has (i2, i7). Each becomes an i32 or i64 that holds
 * it zero-extended. A function with an instruction not listed in known() stays as it is, for air2nir to refuse. */
struct WidenOddIntegers : PassInfoMixin<WidenOddIntegers> {
   static unsigned width(const Type *t)
   {
      const unsigned n = t->isIntOrIntVectorTy() ? t->getScalarSizeInBits() : 0;
      return n == 1 || n == 8 || n == 16 || n == 32 || n == 64 ? 0 : n;
   }
   static Type *wide(Type *t) { return t->getWithNewBitWidth(width(t) > 32 ? 64 : 32); }

   static bool known(const Instruction &i)
   {
      if (width(i.getType()) > 64 || any_of(i.operands(), [](const Use &u) { return width(u->getType()) > 64; }))
         return false;
      if (const auto *call = dyn_cast<IntrinsicInst>(&i)) {
         switch (call->getIntrinsicID()) {
         case Intrinsic::bitreverse: case Intrinsic::bswap: case Intrinsic::ctpop: case Intrinsic::ctlz: case Intrinsic::cttz:
         case Intrinsic::umin: case Intrinsic::umax: case Intrinsic::smin: case Intrinsic::smax: return true;
         default: return false;
         }
      }
      return isa<BinaryOperator, ICmpInst, SelectInst, PHINode, FreezeInst, TruncInst, ZExtInst, SExtInst, UIToFPInst,
                 SIToFPInst, ExtractElementInst, InsertElementInst, ShuffleVectorInst>(i);
   }

   PreservedAnalyses run(Function &f, FunctionAnalysisManager &)
   {
      if (f.isDeclaration())
         return PreservedAnalyses::all();
      const bool cut = removeUnreachableBlocks(f); /* the walk below doesn't reach them */
      SmallVector<Instruction *, 32> work;
      ReversePostOrderTraversal<Function *> order(&f);
      for (BasicBlock *bb : order)
         for (Instruction &i : *bb)
            if (width(i.getType()) || any_of(i.operands(), [](const Use &u) { return width(u->getType()); })) {
               if (!known(i))
                  return cut ? PreservedAnalyses::none() : PreservedAnalyses::all();
               work.push_back(&i);
            }
      DenseMap<Value *, Value *> now;
      for (Instruction *i : work)
         if (auto *phi = dyn_cast<PHINode>(i))
            now[phi] = PHINode::Create(wide(phi->getType()), phi->getNumIncomingValues(), "", phi->getIterator());
      for (Instruction *i : work)
         if (!isa<PHINode>(i))
            now[i] = widen(*i, now);
      for (Instruction *i : work)
         if (auto *phi = dyn_cast<PHINode>(i))
            for (unsigned k = 0; k < phi->getNumIncomingValues(); k++) {
               IRBuilder<> b(phi->getIncomingBlock(k)->getTerminator());
               cast<PHINode>(now[phi])->addIncoming(value(b, phi->getIncomingValue(k), now), phi->getIncomingBlock(k));
            }
      for (Instruction *i : work) {
         if (!width(i->getType()))
            i->replaceAllUsesWith(now[i]);
         i->dropAllReferences();
      }
      for (Instruction *i : work)
         i->eraseFromParent();
      return work.empty() && !cut ? PreservedAnalyses::all() : PreservedAnalyses::none();
   }

   /* what stands for v: only constants are not in the map */
   static Value *value(IRBuilder<> &b, Value *v, DenseMap<Value *, Value *> &now)
   {
      if (Value *n = now.lookup(v))
         return n;
      return width(v->getType()) ? b.CreateZExt(v, wide(v->getType())) : v;
   }
   static Value *mask(IRBuilder<> &b, Value *v, unsigned n)
   {
      return b.CreateAnd(v, ConstantInt::get(v->getType(), maskTrailingOnes<uint64_t>(n)));
   }

   static Value *widen(Instruction &i, DenseMap<Value *, Value *> &now)
   {
      IRBuilder<> b(&i);
      const unsigned to = width(i.getType());
      const auto in = [&](unsigned k) { return value(b, i.getOperand(k), now); };
      const auto sign = [&](unsigned k) { /* sign-extended */
         Value *v = in(k);
         const unsigned n = width(i.getOperand(k)->getType());
         if (!n)
            return v;
         Constant *up = ConstantInt::get(v->getType(), v->getType()->getScalarSizeInBits() - n);
         return b.CreateAShr(b.CreateShl(v, up), up);
      };
      const auto out = [&](Value *v) { return to ? mask(b, v, to) : v; };
      Type *t = to ? wide(i.getType()) : i.getType();
      if (auto *op = dyn_cast<BinaryOperator>(&i)) {
         const auto code = op->getOpcode();
         if (code == Instruction::SDiv || code == Instruction::SRem)
            return out(b.CreateBinOp(code, sign(0), sign(1)));
         if (code == Instruction::AShr)
            return out(b.CreateAShr(sign(0), in(1)));
         return out(b.CreateBinOp(code, in(0), in(1)));
      }
      if (auto *cmp = dyn_cast<ICmpInst>(&i))
         return cmp->isSigned() ? b.CreateICmp(cmp->getPredicate(), sign(0), sign(1)) : b.CreateICmp(cmp->getPredicate(), in(0), in(1));
      if (auto *call = dyn_cast<IntrinsicInst>(&i)) {
         const Intrinsic::ID id = call->getIntrinsicID();
         Constant *spare = ConstantInt::get(t, t->getScalarSizeInBits() - to);
         switch (id) {
         case Intrinsic::bitreverse: case Intrinsic::bswap: return b.CreateLShr(b.CreateUnaryIntrinsic(id, in(0)), spare);
         case Intrinsic::ctpop: return b.CreateUnaryIntrinsic(id, in(0));
         case Intrinsic::ctlz: return b.CreateSub(b.CreateBinaryIntrinsic(id, in(0), b.getFalse()), spare);
         case Intrinsic::cttz: /* the bit above it stops the count for 0 */
            return b.CreateBinaryIntrinsic(id, b.CreateOr(in(0), ConstantInt::get(t, uint64_t(1) << to)), b.getFalse());
         case Intrinsic::smin: case Intrinsic::smax: return out(b.CreateBinaryIntrinsic(id, sign(0), sign(1)));
         default: return b.CreateBinaryIntrinsic(id, in(0), in(1));
         }
      }
      switch (i.getOpcode()) {
      case Instruction::Select: return b.CreateSelect(in(0), in(1), in(2));
      case Instruction::Freeze: return out(b.CreateFreeze(in(0)));
      case Instruction::Trunc: case Instruction::ZExt: return out(b.CreateZExtOrTrunc(in(0), t));
      case Instruction::SExt: return out(b.CreateSExtOrTrunc(sign(0), t));
      case Instruction::UIToFP: return b.CreateUIToFP(in(0), t);
      case Instruction::SIToFP: return b.CreateSIToFP(sign(0), t);
      case Instruction::ExtractElement: return b.CreateExtractElement(in(0), in(1));
      case Instruction::InsertElement: return b.CreateInsertElement(in(0), in(1), in(2));
      default: return b.CreateShuffleVector(in(0), in(1), cast<ShuffleVectorInst>(i).getShuffleMask());
      }
   }
};

/* A struct with an array that is indexed at run time stays in thread memory as a whole, as SROA doesn't take such an alloca
 * apart: Cycles' ShaderData ends with its 64 closures, so its position, normals, flags and counts, which every step reads,
 * would be loads and stores too. An index into an array stays inside that array (outside is undefined in Metal), so the
 * array gets an alloca of its own, and so does each part that is only reached at constant offsets. SROA turns those into
 * values. An alloca with a use that isn't understood stays whole. */
struct SplitIndexedStructs : PassInfoMixin<SplitIndexedStructs> {
   struct Span { uint64_t lo, hi; };
   struct Ptr {
      bool exact;
      int64_t off;  /* exact: the byte it points to */
      Span in;      /* else: the array it stays in */
      bool operator==(const Ptr &o) const { return exact == o.exact && (exact ? off == o.off : in.lo == o.in.lo && in.hi == o.in.hi); }
   };

   /* From the first to the last array in a type whose elements take `stride` bytes (0: any array). It isn't looked for
    * inside of an array's elements: such a one counts for the outer array. */
   static void arrays_in(const DataLayout &dl, Type *t, uint64_t base, uint64_t stride, Span &out)
   {
      if (auto *st = dyn_cast<StructType>(t)) {
         const StructLayout *l = dl.getStructLayout(st);
         for (unsigned i = 0; i < st->getNumElements(); i++)
            arrays_in(dl, st->getElementType(i), base + l->getElementOffset(i).getFixedValue(), stride, out);
         return;
      }
      if (!isa<ArrayType>(t))
         return;
      for (Type *in = t; auto *a = dyn_cast<ArrayType>(in); in = a->getElementType()) {
         const uint64_t each = dl.getTypeAllocSize(a->getElementType()).getFixedValue();
         if (stride && each != stride && !isa<StructType>(a->getElementType()))
            continue;
         const uint64_t end = base + dl.getTypeAllocSize(t).getFixedValue();
         out = out.hi ? Span{std::min(out.lo, base), std::max(out.hi, end)} : Span{base, end};
         return;
      }
   }

   struct Split {
      AllocaInst *a;
      const DataLayout &dl;
      Span whole;
      MapVector<Value *, Ptr> at;
      SmallVector<Value *, 32> work;
      SmallVector<std::pair<Use *, Span>, 32> uses; /* exact pointers and the bytes that each use of one reaches */
      SmallVector<Span, 32> spans;
      SmallVector<Instruction *, 8> marks, fills;
      bool indexed = false;
      const User *odd = nullptr;

      Split(AllocaInst *a, uint64_t size) : a(a), dl(a->getDataLayout()), whole{0, size} {}

      /* Where arithmetic on a pointer to this byte can lead, if only its steps are known. LLVM may have moved a constant
       * from the index into the byte, so it needn't be in the array that is meant: all with such steps count. */
      Span around(int64_t off, uint64_t stride = 0)
      {
         Span s = {0, 0};
         arrays_in(dl, a->getAllocatedType(), 0, stride, s);
         return (int64_t)s.lo <= off && off < (int64_t)s.hi ? s : whole;
      }
      /* An array that begins where the alloca ends: Cycles uses ShaderData without its closures in a smaller alloca. Nothing
       * can reach it, or the kernel would write over something else, so its pointers need not point anywhere. */
      Span beyond() { return {whole.hi, whole.hi + 1}; }
      bool is_beyond(const Span &s) { return s.lo >= whole.hi; }
      Span reach(const Ptr &p) { return !p.exact ? p.in : p.off >= (int64_t)whole.hi ? beyond() : around(p.off); }
      Span both(Span x, Span y)
      {
         if (is_beyond(x) || is_beyond(y))
            return is_beyond(x) ? y : x;
         return {std::min(x.lo, y.lo), std::max(x.hi, y.hi)};
      }

      static void show(const char *why, const Value *v)
      {
         std::string t;
         raw_string_ostream(t) << *v;
         fprintf(stderr, "%s %.300s\n", why, t.c_str());
      }
      unsigned told = 0;
      void tell(Value *v, const Span &s, const char *why)
      {
         if (s.lo || s.hi != whole.hi || !getenv("WINDFALL_SIZES") || told++ > 7)
            return;
         show(why, v);
         if (auto *u = dyn_cast<User>(v))
            for (Use &o : u->operands())
               if (at.count(o) && isa<Instruction>(o))
                  show("   of", o);
      }
      void note(Value *v, Ptr p)
      {
         if (!p.exact)
            tell(v, p.in, "WHOLE");
         auto it = at.find(v);
         if (it == at.end()) {
            at.insert({v, p});
         } else {
            if (it->second == p)
               return;
            const Ptr n = {false, 0, both(reach(it->second), reach(p))};
            if (it->second == n)
               return;
            it->second = n;
         }
         work.push_back(v);
      }

      /* What a run-time index counts: gep's own stride, times a factor of the index */
      static uint64_t stride_of(Value *index, uint64_t scale)
      {
         using namespace PatternMatch;
         const APInt *c;
         while (match(index, m_ZExtOrSExt(m_Value(index))))
            ;
         if (match(index, m_Mul(m_Value(), m_APInt(c))) && c->isStrictlyPositive())
            return scale * c->getLimitedValue(1u << 20);
         if (match(index, m_Shl(m_Value(), m_APInt(c))))
            return scale << c->getLimitedValue(20);
         return scale;
      }

      bool step(GetElementPtrInst *g, const Ptr &from)
      {
         if (!from.exact) {
            note(g, from);
            return true;
         }
         int64_t off = from.off;
         Type *outer = nullptr; /* what the index picks from; none for the first one, which only steps */
         for (auto it = gep_type_begin(g), end = gep_type_end(g); it != end; outer = it.getIndexedType(), ++it) {
            Value *index = it.getOperand();
            if (index->getType()->isVectorTy())
               return false;
            if (StructType *st = it.getStructTypeOrNull()) {
               off += (int64_t)dl.getStructLayout(st)->getElementOffset((unsigned)cast<ConstantInt>(index)->getZExtValue()).getFixedValue();
               continue;
            }
            const uint64_t scale = it.getSequentialElementStride(dl).getFixedValue();
            if (auto *c = dyn_cast<ConstantInt>(index)) {
               off += c->getSExtValue() * (int64_t)scale;
               continue;
            }
            indexed = true;
            Span in = whole;
            if (outer && off >= (int64_t)whole.hi)
               in = beyond();
            else if (outer && off >= 0) /* a[i] itself */
               in = {(uint64_t)off, std::min(whole.hi, (uint64_t)off + dl.getTypeAllocSize(outer).getFixedValue())};
            else if (!outer)
               in = around(off, stride_of(index, scale));
            note(g, {false, 0, in});
            return true;
         }
         note(g, {true, off, {}});
         return true;
      }

      /* A function of Metal's library with a second result: as large as the first */
      static CallInst *two_results(User *u)
      {
         auto *c = dyn_cast<CallInst>(u);
         Function *f = c ? c->getCalledFunction() : nullptr;
         return f && f->isDeclaration() && f->getName().starts_with("air.") && f->getReturnType()->isFPOrFPVectorTy() ? c : nullptr;
      }
      static bool plain(User *u)
      {
         if (isa<ICmpInst>(u))
            return true; /* collect() looks at what it is compared with */
         if (auto *c = dyn_cast<IntrinsicInst>(u))
            return c->isLifetimeStartOrEnd() || isa<MemIntrinsic>(c);
         if (auto *l = dyn_cast<LoadInst>(u))
            return l->isSimple();
         if (auto *s = dyn_cast<StoreInst>(u))
            return s->isSimple();
         return two_results(u);
      }

      bool walk()
      {
         note(a, {true, 0, {}});
         while (!work.empty()) {
            Value *v = work.pop_back_val();
            const Ptr p = at[v];
            for (User *u : v->users()) {
               if (auto *g = dyn_cast<GetElementPtrInst>(u)) {
                  if (!step(g, p)) {
                     odd = u;
                     return false;
                  }
               } else if (isa<BitCastInst>(u)) {
                  note(u, p); /* from when pointers had types */
               } else if (isa<PHINode, SelectInst>(u)) {
                  note(u, {false, 0, reach(p)}); /* its other values aren't this pointer */
               } else if (!plain(u)) {
                  odd = u;
                  return false;
               }
            }
         }
         return true;
      }

      /* the bytes of each use, now that every pointer's place is known */
      bool collect()
      {
         for (auto &[v, p] : at) {
            if (!p.exact && !is_beyond(p.in))
               spans.push_back(p.in);
            for (Use &use : v->uses()) {
               auto *u = cast<Instruction>(use.getUser());
               odd = u;
               if (auto *c = dyn_cast<IntrinsicInst>(u); c && c->isLifetimeStartOrEnd()) {
                  marks.push_back(c);
                  continue;
               }
               if (auto *i = dyn_cast<ICmpInst>(u)) {
                  Value *other = i->getOperand(1 - use.getOperandNo());
                  Span s = {0, 0};
                  if (at.count(other)) { /* both must stay in one alloca */
                     const Ptr &q = at[other];
                     if (p.exact && q.exact)
                        return false;
                     s = both(p.exact ? q.in : p.in, q.exact ? p.in : q.in);
                     if (!is_beyond(s))
                        spans.push_back(s);
                  } else if (!isa<ConstantPointerNull>(other)) {
                     return false;
                  }
                  if (p.exact)
                     uses.push_back({&use, s});
                  continue;
               }
               if (!p.exact)
                  continue; /* stays in its array */
               int64_t bytes = 0;
               Span s;
               if (auto *m = dyn_cast<MemIntrinsic>(u)) {
                  auto *t = dyn_cast<MemTransferInst>(m);
                  auto *len = dyn_cast<ConstantInt>(m->getLength());
                  if (!len || m->isVolatile() || p.off < 0 || p.off + len->getZExtValue() > whole.hi ||
                      (t && at.count(t->getRawDest()) && at.count(t->getRawSource())))
                     return false;
                  fills.push_back(m); /* cut where the parts are */
                  continue;
               } else if (auto *l = dyn_cast<LoadInst>(u)) {
                  bytes = dl.getTypeStoreSize(l->getType()).getFixedValue();
               } else if (auto *st = dyn_cast<StoreInst>(u)) {
                  bytes = use.getOperandNo() ? dl.getTypeStoreSize(st->getValueOperand()->getType()).getFixedValue() : 0;
               } else if (isa<GetElementPtrInst, BitCastInst>(u) && at[u].exact) {
                  continue;
               } else if (auto *c = two_results(u)) {
                  bytes = dl.getTypeStoreSize(c->getType()).getFixedValue();
               }
               if (!bytes)
                  s = isa<StoreInst>(u) ? reach(p) : at[u].in;
               else if (p.off >= (int64_t)whole.hi)
                  s = beyond();
               else if (p.off < 0)
                  return false;
               else
                  s = {(uint64_t)p.off, (uint64_t)(p.off + bytes)};
               if (!is_beyond(s) && s.hi > whole.hi)
                  return false;
               tell(u, s, "WHOLE by its use");
               uses.push_back({&use, s});
               if (s.hi > s.lo && !is_beyond(s))
                  spans.push_back(s);
            }
         }
         return true;
      }

      bool say(const char *what)
      {
         if (getenv("WINDFALL_SIZES")) {
            StringRef n = cast<StructType>(a->getAllocatedType())->hasName() ? a->getAllocatedType()->getStructName() : "?";
            fprintf(stderr, "SPLIT %.*s, %llu bytes: %s\n", (int)n.size(), n.data(), (unsigned long long)whole.hi, what);
            if (odd && !strncmp(what, "a use", 5)) {
               std::string t;
               raw_string_ostream(t) << *odd;
               fprintf(stderr, "SPLIT  %s\n", t.c_str());
            }
         }
         return false;
      }
      bool run()
      {
         if (getenv("MFCS_NO_SPLIT"))
            return false;
         if (!walk())
            return say("a use that isn't understood");
         if (!indexed)
            return say("not indexed");
         if (!collect() || spans.empty())
            return say("a use that isn't understood (2)");
         for (Span &s : spans) /* thread memory is kept in words */
            s = {s.lo & ~(uint64_t)3, std::min(alignTo(s.hi, 4), whole.hi)};
         llvm::sort(spans, [](const Span &x, const Span &y) { return x.lo < y.lo; });
         struct Part { Span s; uint64_t from; AllocaInst *a; };
         SmallVector<Part, 32> parts;
         for (const Span &s : spans) {
            if (parts.empty() || s.lo >= parts.back().s.hi)
               parts.push_back({s, 0, nullptr});
            else
               parts.back().s.hi = std::max(parts.back().s.hi, s.hi);
         }
         bool cut = parts.size() > 1;
         for (auto &[use, s] : uses)
            cut |= is_beyond(s);
         if (!cut)
            return say("one part");
         /* trial: big structs whole ("whole"), or only what is written in loops stays beside the array ("loop") */
         const char *big = getenv("MFCS_SPLIT_BIG");
         AllocaInst *shared = nullptr;
         SmallVector<bool, 32> stays(parts.size(), false);
         if (big && whole.hi > 1024) {
            if (!strcmp(big, "whole"))
               return say("kept whole");
            DominatorTree dt(*a->getFunction());
            LoopInfo li(dt);
            const auto keep = [&](uint64_t lo, uint64_t hi) {
               for (unsigned i = 0; i < parts.size(); i++)
                  stays[i] = stays[i] || (parts[i].s.lo < hi && lo < parts[i].s.hi);
            };
            for (auto &[v, p] : at)
               if (!p.exact && !is_beyond(p.in))
                  keep(p.in.lo, p.in.hi);
            for (auto &[use, s] : uses) {
               auto *u = cast<Instruction>(use->getUser());
               if (li.getLoopFor(u->getParent()) && !isa<LoadInst>(u) && s.hi > s.lo && !is_beyond(s))
                  keep(s.lo, s.hi);
            }
            for (Instruction *i : fills)
               if (li.getLoopFor(i->getParent()) && at.count(cast<MemIntrinsic>(i)->getRawDest())) {
                  const uint64_t off = (uint64_t)at[cast<MemIntrinsic>(i)->getRawDest()].off;
                  keep(off, off + cast<ConstantInt>(cast<MemIntrinsic>(i)->getLength())->getZExtValue());
               }
         }
         say("SPLIT");
         IRBuilder<> top(a);
         if (big && whole.hi > 1024) {
            shared = top.CreateAlloca(ArrayType::get(top.getInt8Ty(), whole.hi), a->getAddressSpace());
            shared->setAlignment(a->getAlign());
         }
         for (Part &p : parts) {
            if (stays[&p - parts.begin()]) {
               p.from = 0;
               p.a = shared;
               if (getenv("WINDFALL_SIZES"))
                  fprintf(stderr, "PART %llu to %llu stays\n", (unsigned long long)p.s.lo, (unsigned long long)p.s.hi);
               continue;
            }
            p.from = alignDown(p.s.lo, a->getAlign().value()); /* so that every address keeps its alignment */
            p.a = top.CreateAlloca(ArrayType::get(top.getInt8Ty(), p.s.hi - p.from), a->getAddressSpace());
            p.a->setAlignment(a->getAlign());
            p.a->setName(Twine("part_") + Twine(whole.hi) + "_" + Twine(p.s.lo) + "_" + Twine(p.s.hi));
            if (getenv("WINDFALL_SIZES"))
               fprintf(stderr, "PART %llu to %llu\n", (unsigned long long)p.s.lo, (unsigned long long)p.s.hi);
         }
         const auto pointer = [&](Instruction *before, int64_t off, uint64_t inside) -> Value * {
            const Part *p = &parts[0];
            for (const Part &q : parts)
               if (q.s.lo <= inside)
                  p = &q;
            IRBuilder<> b(before);
            return b.CreateConstGEP1_64(b.getInt8Ty(), p->a, (uint64_t)(off - (int64_t)p->from));
         };
         for (auto &[use, s] : uses) {
            auto *u = cast<Instruction>(use->getUser());
            if (isa<ICmpInst>(u) && s.hi == 0) {
               use->set(parts[0].a); /* compared with null, which it isn't wherever it points */
               continue;
            }
            if (!at.count(use->get()))
               continue; /* set with the phi's other edge from the block */
            const int64_t off = at[use->get()].off;
            auto *phi = dyn_cast<PHINode>(u);
            Instruction *before = phi ? phi->getIncomingBlock(*use)->getTerminator() : u;
            Value *n = is_beyond(s) ? PoisonValue::get(a->getType()) : pointer(before, off, s.lo);
            if (phi) { /* the same value for each edge from one block */
               BasicBlock *from = phi->getIncomingBlock(*use);
               Value *old = use->get();
               for (unsigned k = 0; k < phi->getNumIncomingValues(); k++)
                  if (phi->getIncomingBlock(k) == from && phi->getIncomingValue(k) == old)
                     phi->setIncomingValue(k, n);
               continue;
            }
            use->set(n);
         }
         for (Instruction *i : fills) {
            auto *m = cast<MemIntrinsic>(i);
            auto *t = dyn_cast<MemTransferInst>(i);
            const bool source = t && at.count(t->getRawSource());
            const uint64_t off = (uint64_t)at[source ? t->getRawSource() : m->getRawDest()].off, n = cast<ConstantInt>(m->getLength())->getZExtValue();
            IRBuilder<> b(i);
            for (const Part &p : parts) {
               const uint64_t lo = std::max(p.s.lo, off), hi = std::min(p.s.hi, off + n);
               if (lo >= hi)
                  continue;
               Value *mine = b.CreateConstGEP1_64(b.getInt8Ty(), p.a, lo - p.from);
               const Align own = commonAlignment(a->getAlign(), lo);
               if (!t) {
                  b.CreateMemSet(mine, cast<MemSetInst>(i)->getValue(), hi - lo, own);
                  continue;
               }
               Value *other = b.CreateConstGEP1_64(b.getInt8Ty(), source ? t->getRawDest() : t->getRawSource(), lo - off);
               const Align theirs = commonAlignment((source ? t->getDestAlign() : t->getSourceAlign()).valueOrOne(), lo - off);
               if (source)
                  b.CreateMemCpy(other, theirs, mine, own, hi - lo);
               else
                  b.CreateMemCpy(mine, own, other, theirs, hi - lo);
            }
            i->eraseFromParent();
         }
         for (Instruction *i : marks)
            i->eraseFromParent();
         /* the exact pointers are left, each used by others of them only */
         SmallVector<Instruction *, 32> dead;
         for (auto &[v, p] : at)
            if (p.exact)
               dead.push_back(cast<Instruction>(v));
         for (Instruction *i : dead)
            i->dropAllReferences();
         for (Instruction *i : dead)
            i->eraseFromParent();
         return true;
      }
   };

   /* `c ? s.normal : s.array[i].normal` picks one of two pointers, which would keep the field and the array together. If it
    * is only loaded from, each side loads for itself. That needs a branch: an index may only be good on its own side. */
   static bool split_picks(Function &f)
   {
      SmallVector<SelectInst *, 8> picks;
      for (Instruction &i : instructions(f)) {
         auto *s = dyn_cast<SelectInst>(&i);
         if (!s || !s->getType()->isPointerTy() || s->use_empty())
            continue;
         const DataLayout &dl = f.getDataLayout();
         APInt x(dl.getIndexTypeSizeInBits(s->getType()), 0), y = x;
         Value *t = s->getTrueValue()->stripAndAccumulateConstantOffsets(dl, x, true);
         Value *e = s->getFalseValue()->stripAndAccumulateConstantOffsets(dl, y, true);
         auto *a = dyn_cast<AllocaInst>(getUnderlyingObject(t));
         if (!a || !isa<StructType>(a->getAllocatedType()) || getUnderlyingObject(e) != a || (t == a) == (e == a))
            continue; /* one side at a constant place, the other not */
         if (all_of(s->users(), [](User *u) { auto *l = dyn_cast<LoadInst>(u); return l && l->isSimple(); }))
            picks.push_back(s);
      }
      for (SelectInst *s : picks) {
         for (User *u : make_early_inc_range(s->users())) {
            auto *l = cast<LoadInst>(u);
            IRBuilder<> b(l);
            Instruction *yes, *no;
            SplitBlockAndInsertIfThenElse(b.CreateFreeze(s->getCondition()), l->getIterator(), &yes, &no);
            auto *phi = PHINode::Create(l->getType(), 2, "", l->getParent()->begin());
            for (Instruction *end : {yes, no}) {
               Instruction *mine = l->clone();
               mine->setOperand(0, end == yes ? s->getTrueValue() : s->getFalseValue());
               mine->insertBefore(end->getIterator());
               phi->addIncoming(mine, end->getParent());
            }
            l->replaceAllUsesWith(phi);
            l->eraseFromParent();
         }
         s->eraseFromParent();
      }
      return !picks.empty();
   }

   /* SCCP takes a phi with more than 64 edges for a value that changes. Where the cases of Cycles' switch over all kinds of
    * shader nodes meet, there are 128: they come in through blocks of their own, which SimplifyCFG removes later. */
   static void narrow_joins(Function &f)
   {
      SmallVector<BasicBlock *, 8> wide;
      for (BasicBlock &b : f)
         if (pred_size(&b) > 64 && !b.isEHPad())
            wide.push_back(&b);
      for (BasicBlock *b : wide) {
         MapVector<BasicBlock *, unsigned> from;
         for (BasicBlock *p : predecessors(b))
            from[p]++;
         SmallVector<BasicBlock *, 64> each;
         for (auto &[p, edges] : from) {
            if (edges == 1) {
               each.push_back(p);
               continue;
            }
            auto *one = BasicBlock::Create(f.getContext(), "", &f, b); /* all cases of a switch that lead here */
            BranchInst::Create(b, one);
            p->getTerminator()->replaceSuccessorWith(b, one);
            for (PHINode &phi : b->phis()) {
               Value *v = phi.getIncomingValueForBlock(p);
               phi.removeIncomingValueIf([&](unsigned i) { return phi.getIncomingBlock(i) == p; }, false);
               phi.addIncoming(v, one);
            }
            each.push_back(one);
         }
         for (ArrayRef<BasicBlock *> left = each; each.size() > 64 && !left.empty(); left = left.drop_front(std::min<size_t>(left.size(), 32)))
            SplitBlockPredecessors(b, left.take_front(32), "");
      }
   }

   PreservedAnalyses run(Function &f, FunctionAnalysisManager &fam)
   {
      if (f.isDeclaration())
         return PreservedAnalyses::all();
      bool changed = !getenv("MFCS_NO_SPLIT") && split_picks(f);
      SmallVector<AllocaInst *, 32> all;
      for (Instruction &i : f.getEntryBlock())
         if (auto *a = dyn_cast<AllocaInst>(&i))
            if (isa<StructType>(a->getAllocatedType()) && a->isStaticAlloca() && !a->isArrayAllocation())
               all.push_back(a);
      for (AllocaInst *a : all)
         changed |= Split(a, a->getDataLayout().getTypeAllocSize(a->getAllocatedType()).getFixedValue()).run();
      if (!changed)
         return PreservedAnalyses::all();
      /* Now that they are values, some never change: where Cycles only wants a light's emission, no closure is left to use,
       * and all code that sets one up goes. */
      narrow_joins(f);
      fam.invalidate(f, PreservedAnalyses::none());
      fam.invalidate(f, SROAPass(SROAOptions::PreserveCFG).run(f, fam));
      SCCPPass().run(f, fam);
      if (getenv("WINDFALL_SIZES"))
         for (Instruction &i : f.getEntryBlock())
            if (isa<AllocaInst>(i)) {
               Split::show("LEFT", &i);
               unsigned n = 0;
               for (User *u : i.users())
                  if (!isa<LoadInst>(u) && n++ < 5)
                     Split::show("   by", u);
            }
      if (const char *path = getenv("WINDFALL_LL")) {
         std::error_code e;
         raw_fd_ostream o(path, e);
         o << f;
      }
      return PreservedAnalyses::none();
   }
};

extern "C" int mf_air_matrix_unroll_enabled(void);

extern "C" int
mf_air_run_cleanup_passes(LLVMModuleRef mod)
{
   Module *m = unwrap(mod);
   if (!m)
      return 0;
   keep_inf_nan_semantics(*m);

   LoopAnalysisManager lam;
   FunctionAnalysisManager fam;
   CGSCCAnalysisManager cgam;
   ModuleAnalysisManager mam;

   /* Analyses the passes below query (what PassBuilder::register*Analyses
    * would register, restricted to the Analysis library). */
   fam.registerPass([] {
      AAManager aa;
      aa.registerFunctionAnalysis<BasicAA>();
      aa.registerFunctionAnalysis<ScopedNoAliasAA>();
      aa.registerFunctionAnalysis<TypeBasedAA>();
      return aa;
   });
   fam.registerPass([] { return BasicAA(); });
   fam.registerPass([] { return ScopedNoAliasAA(); });
   fam.registerPass([] { return TypeBasedAA(); });
   fam.registerPass([] { return AssumptionAnalysis(); });
   fam.registerPass([] { return BlockFrequencyAnalysis(); });
   fam.registerPass([] { return BranchProbabilityAnalysis(); });
   fam.registerPass([] { return CycleAnalysis(); });
   fam.registerPass([] { return DemandedBitsAnalysis(); });
   fam.registerPass([] { return DominatorTreeAnalysis(); });
   fam.registerPass([] { return LastRunTrackingAnalysis(); });
   fam.registerPass([] { return LazyValueAnalysis(); });
   fam.registerPass([] { return LoopAnalysis(); });
   fam.registerPass([] { return MemoryDependenceAnalysis(); });
   fam.registerPass([] { return MemorySSAAnalysis(); });
   fam.registerPass([] { return OptimizationRemarkEmitterAnalysis(); });
   fam.registerPass([] { return PhiValuesAnalysis(); });
   fam.registerPass([] { return PostDominatorTreeAnalysis(); });
   fam.registerPass([] { return ScalarEvolutionAnalysis(); });
   fam.registerPass([] { return ShouldNotRunFunctionPassesAnalysis(); });
   fam.registerPass([] { return TargetIRAnalysis(); });
   fam.registerPass([] { return TargetLibraryAnalysis(); });
   fam.registerPass([] { return PassInstrumentationAnalysis(); });

   mam.registerPass([] { return CallGraphAnalysis(); });
   mam.registerPass([] { return GlobalsAA(); });
   mam.registerPass([] { return InlineAdvisorAnalysis(); });
   mam.registerPass([] { return LazyCallGraphAnalysis(); });
   mam.registerPass([] { return ProfileSummaryAnalysis(); });
   mam.registerPass([] { return PassInstrumentationAnalysis(); });

   cgam.registerPass([] { return PassInstrumentationAnalysis(); });
   lam.registerPass([] { return PassInstrumentationAnalysis(); });

   /* the cross-manager proxies (PassBuilder::crossRegisterProxies) */
   mam.registerPass([&] { return FunctionAnalysisManagerModuleProxy(fam); });
   mam.registerPass([&] { return CGSCCAnalysisManagerModuleProxy(cgam); });
   cgam.registerPass([&] { return ModuleAnalysisManagerCGSCCProxy(mam); });
   fam.registerPass([&] { return CGSCCAnalysisManagerFunctionProxy(cgam); });
   fam.registerPass([&] { return ModuleAnalysisManagerFunctionProxy(mam); });
   fam.registerPass([&] { return LoopAnalysisManagerFunctionProxy(lam); });
   lam.registerPass([&] { return FunctionAnalysisManagerLoopProxy(fam); });
   cgam.registerPass([&] { return FunctionAnalysisManagerCGSCCProxy(); });

   FunctionPassManager fpm;
   fpm.addPass(SplitIndexedStructs());
   fpm.addPass(SROAPass(SROAOptions::PreserveCFG));
   fpm.addPass(EarlyCSEPass(/*UseMemorySSA=*/false));
   fpm.addPass(InstCombinePass());   /* VerifyFixpoint is off by default */
   fpm.addPass(DSEPass());
   fpm.addPass(LowerSwitchPass());
   fpm.addPass(SimplifyCFGPass());
   fpm.addPass(LowerSwitchPass());   /* SimplifyCFG turns compare chains back into switches */
   if ((module_uses_simdgroup_matrix(*m) || module_indexes_large_array(*m)) && mf_air_matrix_unroll_enabled() && !getenv("MFCS_NO_MATRIX_UNROLL")) {
      fpm.addPass(LoopSimplifyPass());   /* preheaders/dedicated exits for trip counts */
      fpm.addPass(MarkMatrixLoopsForUnroll());
      fpm.addPass(LoopUnrollPass(LoopUnrollOptions(2, /*OnlyWhenForced=*/true, /*ForgetSCEV=*/false)));
      fpm.addPass(SROAPass(SROAOptions::PreserveCFG));
      fpm.addPass(EarlyCSEPass(/*UseMemorySSA=*/false));
      fpm.addPass(InstCombinePass());
      fpm.addPass(SimplifyCFGPass());
      fpm.addPass(LowerSwitchPass());
      fpm.addPass(FoldMatrixLaneShuffles());
   }

   fpm.addPass(WidenOddIntegers()); /* last: InstCombine would narrow them again */
   ModulePassManager mpm;
   mpm.addPass(GlobalOptPass());
   mpm.addPass(AlwaysInlinerPass());
   mpm.addPass(createModuleToPostOrderCGSCCPassAdaptor(InlinerPass()));
   mpm.addPass(createModuleToFunctionPassAdaptor(std::move(fpm)));
   mpm.run(*m, mam);
   return 1;
}
