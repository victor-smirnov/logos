// Shared MLIR/LLVM lowering tail. See compile_pipeline.hpp for the contract.
//
// Body extracted verbatim from the duplicated chunks at the end of
// main.cpp's user pipeline and emit_module.cpp's compile_to_object.
#include "compile_pipeline.hpp"
#include "jobserver.hpp"
#include "mlir_gen.hpp"
#include "layout_law.hpp"
#include "llvm_compat.hpp"

#include <mlir/Interfaces/FunctionInterfaces.h>
#include <mlir/IR/MLIRContext.h>
#include <mlir/IR/BuiltinOps.h>
#include <mlir/Dialect/Func/IR/FuncOps.h>
#include <mlir/Dialect/Arith/IR/Arith.h>
#include <mlir/Dialect/SCF/IR/SCF.h>
#include <mlir/Dialect/ControlFlow/IR/ControlFlowOps.h>
#include <mlir/Dialect/LLVMIR/LLVMDialect.h>
#include <mlir/Dialect/DLTI/DLTI.h>
#include <mlir/Pass/Pass.h>
#include <mlir/Pass/PassManager.h>
#include <mlir/Transforms/RegionUtils.h>
#include <mlir/Conversion/FuncToLLVM/ConvertFuncToLLVMPass.h>
#include <mlir/Conversion/ArithToLLVM/ArithToLLVM.h>
#include <mlir/Conversion/SCFToControlFlow/SCFToControlFlow.h>
#include <mlir/Conversion/ControlFlowToLLVM/ControlFlowToLLVM.h>
#include <mlir/Conversion/ReconcileUnrealizedCasts/ReconcileUnrealizedCasts.h>
#include <mlir/Target/LLVMIR/Dialect/LLVMIR/LLVMToLLVMIRTranslation.h>
#include <mlir/Target/LLVMIR/Dialect/Builtin/BuiltinToLLVMIRTranslation.h>
#include <mlir/Target/LLVMIR/Export.h>

#include <pthread.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <llvm/Transforms/Utils/ModuleUtils.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <llvm/IR/Module.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/PassManager.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/OptimizationLevel.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>

#include <llvm/MC/MCSubtargetInfo.h>
#include <llvm/Analysis/ModuleSummaryAnalysis.h>
#include <llvm/Transforms/Utils/Cloning.h>
#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/ModuleSummaryIndex.h>
#include <llvm/LTO/Config.h>
#include <llvm/LTO/LTO.h>
#include <llvm/Support/SHA1.h>
#include <llvm/Transforms/IPO/FunctionImport.h>
#include <llvm/Transforms/Utils/FunctionImportUtils.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <thread>
#include <vector>

namespace logos::compiler {

bool mlir_multithreading() {
    static const bool on = std::getenv("LOGOS_MLIR_THREADS") != nullptr;
    return on;
}


std::string resolve_target_cpu(const std::string& target_cpu)
{
    std::string cpu = target_cpu.empty() ? "native" : target_cpu;
    if (cpu == "native")
        cpu = std::string(llvm::sys::getHostCPUName());
    return cpu;
}

bool target_cpu_has_bmi2(const std::string& target_cpu)
{
    std::string cpu = resolve_target_cpu(target_cpu);
    if (cpu == "generic")
        return false;
    // Query the backend's own feature table for the named CPU so the answer
    // matches exactly what the TargetMachine created from `cpu` will accept.
    llvm::InitializeNativeTarget();
    std::string triple = llvm::sys::getDefaultTargetTriple();
    std::string err;
    auto* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target)
        return false;
    std::unique_ptr<llvm::MCSubtargetInfo> sti(
        target->createMCSubtargetInfo(triple, cpu, ""));
    if (!sti)
        return false;
    return sti->checkFeatures("+bmi2");
}

std::string target_data_layout_string(const std::string& target_cpu)
{
    llvm::InitializeNativeTarget();
    std::string triple = llvm::sys::getDefaultTargetTriple();
    std::string err;
    auto* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target) return {};
    llvm::TargetOptions tmopts;
    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
        triple, resolve_target_cpu(target_cpu), "", tmopts, llvm::Reloc::PIC_));
    if (!tm) return {};
    return tm->createDataLayout().getStringRepresentation();
}

static void materialise_vtables(mlir::ModuleOp mod) {
    // ── Materialise static vtable globals (Rust-style .rodata vtables) ──
    // mlir-gen emitted, per (trait,type), a zero-init `constant [N x ptr]`
    // placeholder vtable global + recorded its ordered method symbols in the
    // `logos.vtable_specs` module attr. NOW (post func→llvm) the methods are
    // `llvm.func`, so `llvm.mlir.addressof` of them is valid — rebuild each
    // placeholder's initializer as a static array of method addresses. The
    // result is a read-only relocated constant; no heap, no runtime init
    // (vs. the former malloc-per-coercion vtable leak).
    {
        if (auto specs = mod->getAttrOfType<mlir::ArrayAttr>("logos.vtable_specs")) {
            mlir::OpBuilder b(mod.getContext());
            auto ptr_t = mlir::LLVM::LLVMPointerType::get(mod.getContext());
            for (auto specAttr : specs) {
                auto one = mlir::cast<mlir::ArrayAttr>(specAttr);
                if (one.empty()) continue;
                auto sym = mlir::cast<mlir::StringAttr>(one[0]).getValue();
                auto glob = mod.lookupSymbol<mlir::LLVM::GlobalOp>(sym);
                if (!glob) continue;  // coercion site DCE'd → global unused
                size_t n = one.size() - 1;
                auto arr_type = mlir::LLVM::LLVMArrayType::get(ptr_t, n ? n : 1);
                auto& ir = glob.getInitializerRegion();
                ir.getBlocks().clear();
                auto* blk = b.createBlock(&ir);
                b.setInsertionPointToStart(blk);
                auto loc = glob.getLoc();
                mlir::Value arr = b.create<mlir::LLVM::ZeroOp>(loc, arr_type);
                for (size_t i = 0; i < n; ++i) {
                    auto m = mlir::cast<mlir::StringAttr>(one[i + 1]).getValue();
                    if (m.empty()) continue;  // object-unsafe sentinel → null slot
                    // Rust-faithful vtable header carries usize size/align as
                    // ptr-sized slots — encoded by build_inline_vtable as
                    // `__logos_lit__<N>` strings; here we emit IntToPtr of the
                    // constant instead of AddressOf, keeping the table homogeneous.
                    static constexpr llvm::StringRef LIT_PFX = "__logos_lit__";
                    if (m.starts_with(LIT_PFX)) {
                        int64_t lit = 0;
                        m.substr(LIT_PFX.size()).getAsInteger(10, lit);
                        auto c = b.create<mlir::LLVM::ConstantOp>(
                            loc, b.getI64IntegerAttr(lit));
                        mlir::Value pv = b.create<mlir::LLVM::IntToPtrOp>(loc, ptr_t, c.getResult());
                        arr = b.create<mlir::LLVM::InsertValueOp>(
                            loc, arr, pv, llvm::ArrayRef<int64_t>{(int64_t)i});
                        continue;
                    }
                    // Stored super-vtable pointer (Rust trait-upcasting): the
                    // slot is the address of ANOTHER vtable GLOBAL (not a func),
                    // emitted by ensure_vtable_global for each supertrait so an
                    // `&dyn Sub → &dyn Super` upcast can recover Super's vtable.
                    static constexpr llvm::StringRef VTREF_PFX = "__logos_vtref__";
                    if (m.starts_with(VTREF_PFX)) {
                        auto gsym = m.substr(VTREF_PFX.size());
                        if (!mod.lookupSymbol<mlir::LLVM::GlobalOp>(gsym)) continue;
                        mlir::Value ga = b.create<mlir::LLVM::AddressOfOp>(loc, ptr_t, gsym);
                        // The super vtable's address point, after its type-document slot (ADR 0060 R7).
                        ga = b.create<mlir::LLVM::GEPOp>(loc, ptr_t, ptr_t, ga, llvm::ArrayRef<mlir::LLVM::GEPArg>{int32_t(1)});
                        arr = b.create<mlir::LLVM::InsertValueOp>(
                            loc, arr, ga, llvm::ArrayRef<int64_t>{(int64_t)i});
                        continue;
                    }
                    // ADR 0060 R7: the type document's address, `__logos_tydoc__<offset>:<global>`.
                    static constexpr llvm::StringRef TYDOC_PFX = "__logos_tydoc__";
                    if (m.starts_with(TYDOC_PFX)) {
                        auto [off_s, gsym] = m.substr(TYDOC_PFX.size()).split(':');
                        int64_t off = 0;
                        off_s.getAsInteger(10, off);
                        if (!mod.lookupSymbol<mlir::LLVM::GlobalOp>(gsym)) continue;
                        mlir::Value ga = b.create<mlir::LLVM::AddressOfOp>(loc, ptr_t, gsym);
                        ga = b.create<mlir::LLVM::GEPOp>(loc, ptr_t, b.getI8Type(), ga, llvm::ArrayRef<mlir::LLVM::GEPArg>{int32_t(off)});
                        arr = b.create<mlir::LLVM::InsertValueOp>(
                            loc, arr, ga, llvm::ArrayRef<int64_t>{(int64_t)i});
                        continue;
                    }
                    if (!mod.lookupSymbol<mlir::LLVM::LLVMFuncOp>(m)) continue;
                    mlir::Value fa = b.create<mlir::LLVM::AddressOfOp>(loc, ptr_t, m);
                    arr = b.create<mlir::LLVM::InsertValueOp>(
                        loc, arr, fa, llvm::ArrayRef<int64_t>{(int64_t)i});
                }
                b.create<mlir::LLVM::ReturnOp>(loc, arr);
            }
            mod->removeAttr("logos.vtable_specs");
        }
    }

}

bool lower_mlir_to_llvm_dialect(mlir::ModuleOp module) {
    // A match whose early arm is irrefutable leaves the later arms' blocks with
    // no predecessors — a surgical dead-block sweep, no folding of live code
    // (unlike a full canonicalize).
    // Every function: a closure body is an `llvm.func` already.
    mlir::IRRewriter rewriter(module.getContext());
    module.walk([&](mlir::FunctionOpInterface fn) {
        if (!fn.getFunctionBody().empty())
            (void)mlir::eraseUnreachableBlocks(rewriter, fn.getFunctionBody());
    });
    // The private declarations nothing references (every binary-linked stdlib
    // fn is declared, ~6700) go before they are converted and translated. A
    // vtable slot is named only in `logos.vtable_specs` (materialised after
    // lowering), so those names are kept; definitions are never touched.
    {
        std::unordered_set<std::string> used;
        // Every symbol reference in every op's attributes (SymbolTable::
        // getSymbolUses gives up on an op it cannot classify).
        for_each_symbol_use(module, [&](llvm::StringRef n) { used.insert(n.str()); });
        if (auto specs = module->getAttrOfType<mlir::ArrayAttr>("logos.vtable_specs"))
            for (auto one : specs)
                if (auto arr = mlir::dyn_cast<mlir::ArrayAttr>(one))
                    for (auto e : arr)
                        if (auto s = mlir::dyn_cast<mlir::StringAttr>(e)) used.insert(s.str());
        std::vector<mlir::func::FuncOp> dead;
        for (auto f : module.getOps<mlir::func::FuncOp>())
            if (f.isExternal() && f.isPrivate() && !used.count(f.getName().str())) dead.push_back(f);
        for (auto f : dead) f.erase();
    }
    mlir::PassManager pm(module.getContext());
    pm.addPass(logos::compat::create_scf_to_cf_pass());
    pm.addPass(mlir::createConvertControlFlowToLLVMPass());
    pm.addPass(mlir::createArithToLLVMConversionPass());
    pm.addPass(mlir::createConvertFuncToLLVMPass());
    pm.addPass(mlir::createReconcileUnrealizedCastsPass());
    if (mlir::failed(pm.run(module))) return false;
    materialise_vtables(module);
    return true;
}

namespace {

// L-IR → MLIR → LLVM IR in `llvm_ctx`. Null with *rc set when the caller is done:
// rc 0 after an --emit-mlir print, non-zero on a failure (already reported).
std::unique_ptr<llvm::Module> lower_to_llvm_ir(lir::LProgram& prog, const LowerEmitOpts& opts,
                                               llvm::LLVMContext& llvm_ctx, int* rc) {
    *rc = 1;
    mlir::MLIRContext mlir_ctx(mlir_multithreading() ? mlir::MLIRContext::Threading::ENABLED
                                                     : mlir::MLIRContext::Threading::DISABLED);
    mlir_ctx.getOrLoadDialect<mlir::func::FuncDialect>();
    mlir_ctx.getOrLoadDialect<mlir::arith::ArithDialect>();
    mlir_ctx.getOrLoadDialect<mlir::scf::SCFDialect>();
    mlir_ctx.getOrLoadDialect<mlir::cf::ControlFlowDialect>();
    mlir_ctx.getOrLoadDialect<mlir::LLVM::LLVMDialect>();
    mlir_ctx.getOrLoadDialect<mlir::DLTIDialect>();

    auto mlir_module = mlir_gen(mlir_ctx, prog, opts.debug_info, opts.source_path,
                                opts.overflow_checks,
                                target_cpu_has_bmi2(opts.target_cpu),
                                opts.target_cpu,
                                opts.shard_index, opts.shard_count, /*metaprog_round=*/false,
                                /*body_roots=*/nullptr, opts.rtti);
    if (std::getenv("LOGOS_DUMP_MLIR")) mlir_module->dump();
    if (!mlir_module) {
        std::fprintf(stderr, "logosc: MLIR generation failed\n");
        return nullptr;
    }

    // --dump-metaprog phase 2: post-mono MLIR snapshot.
    if (!opts.dump_metaprog_dir.empty()) {
        std::string mlir_text;
        {
            llvm::raw_string_ostream os(mlir_text);
            mlir_module->print(os);
        }
        std::string path = opts.dump_metaprog_dir + "/_global_post_mono.mlir";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fwrite(mlir_text.data(), 1, mlir_text.size(), f);
            std::fclose(f);
        }
    }

    if (opts.emit_mlir) { mlir_module->dump(); *rc = 0; return nullptr; }

    // ── MLIR → LLVM dialect ────────────────────────────────────
    if (std::getenv("LOGOS_DUMP_MLIR")) mlir_module->dump();
    if (!lower_mlir_to_llvm_dialect(*mlir_module)) {
        std::fprintf(stderr, "logosc: MLIR lowering failed\n");
        return nullptr;
    }

    // ── MLIR LLVM dialect → LLVM IR ────────────────────────────
    mlir::registerBuiltinDialectTranslation(mlir_ctx);
    mlir::registerLLVMDialectTranslation(mlir_ctx);
    auto llvm_module = mlir::translateModuleToLLVMIR(*mlir_module, llvm_ctx);
    if (!llvm_module) {
        std::fprintf(stderr, "logosc: LLVM IR translation failed\n");
        return nullptr;
    }
    // A `#![no_main]` object's initializer (mlir_gen pass 3b) as an ELF constructor.
    if (auto ctor = (*mlir_module)->getAttrOfType<mlir::StringAttr>("logos.program_ctor"))
        if (auto* fn = llvm_module->getFunction(ctor.getValue()))
            llvm::appendToGlobalCtors(*llvm_module, fn, 65535);

    // --dump-metaprog phase 3: post-mlirgen LLVM IR snapshot.
    if (!opts.dump_metaprog_dir.empty()) {
        std::string ll_text;
        {
            llvm::raw_string_ostream os(ll_text);
            llvm_module->print(os, nullptr);
        }
        std::string path = opts.dump_metaprog_dir + "/_global_post_mlirgen.ll";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fwrite(ll_text.data(), 1, ll_text.size(), f);
            std::fclose(f);
        }
    }

    // Drop glue is LinkOnceODR from mlir_gen on (emit_drop_in_place_glue): every
    // object (unit, archive, program) whose vtable names it emits it.

    logos::compat::set_default_target_triple(*llvm_module);
    *rc = 0;
    return llvm_module;
}

std::unique_ptr<llvm::TargetMachine> make_target_machine(llvm::Module& m, const LowerEmitOpts& opts) {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();   // inline asm (asm!) is parsed by the object streamer

    std::string err;
    auto* target = llvm::TargetRegistry::lookupTarget(m.getTargetTriple(), err);
    if (!target) {
        std::fprintf(stderr, "logosc: target lookup failed: %s\n", err.c_str());
        return nullptr;
    }
    auto llvm_opt = [&]() -> llvm::CodeGenOptLevel {
        switch (opts.opt_level) {
            case 1: return llvm::CodeGenOptLevel::Less;
            case 2: return llvm::CodeGenOptLevel::Default;
            case 3: return llvm::CodeGenOptLevel::Aggressive;
            default: return llvm::CodeGenOptLevel::None;
        }
    }();
    llvm::TargetOptions tmopts;
    tmopts.FunctionSections = opts.function_sections;
    tmopts.DataSections     = opts.function_sections;
    // Target CPU: "native" (default — the host CPU: popcnt, BMI2, AVX/AVX2/AVX-512
    // as the host has them; a C++ build with -march=native is the floor we are
    // priced against) unless the caller asked for another via `-C target-cpu=`;
    // "generic" is the portable x86-64 baseline (SSE2). The CPU name alone enables that CPU's
    // default feature set in the backend.
    std::string cpu = resolve_target_cpu(opts.target_cpu);
    auto tm = std::unique_ptr<llvm::TargetMachine>(target->createTargetMachine(
        m.getTargetTriple(), cpu, "", tmopts, llvm::Reloc::PIC_, std::nullopt, llvm_opt));
    m.setDataLayout(tm->createDataLayout());
    return tm;
}

enum class OptStage { PerModule, ThinPreLink, ThinBackend };

// The LLVM pipeline at opts.opt_level. ThinPreLink also returns the module's summary;
// ThinBackend reads the combined index `import`.
std::unique_ptr<llvm::ModuleSummaryIndex> optimise(llvm::Module& m, llvm::TargetMachine& tm,
                                                   const LowerEmitOpts& opts, OptStage stage,
                                                   const llvm::ModuleSummaryIndex* import = nullptr) {
    auto pb_opt = [&]() -> llvm::OptimizationLevel {
        switch (opts.opt_level) {
            case 1: return llvm::OptimizationLevel::O1;
            case 2: return llvm::OptimizationLevel::O2;
            case 3: return llvm::OptimizationLevel::O3;
            default: return llvm::OptimizationLevel::O0;
        }
    }();
    llvm::LoopAnalysisManager     lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager    cgam;
    llvm::ModuleAnalysisManager   mam;
    // The default PipelineTuningOptions leave SLP vectorization off; clang and
    // rustc run both vectorizers at O2+.
    llvm::PipelineTuningOptions pto;
    pto.LoopVectorization = opts.opt_level > 1;
    pto.SLPVectorization  = opts.opt_level > 1;
    llvm::PassBuilder pb(&tm, pto);
    pb.registerModuleAnalyses(mam);
    pb.registerCGSCCAnalyses(cgam);
    pb.registerFunctionAnalyses(fam);
    pb.registerLoopAnalyses(lam);
    pb.crossRegisterProxies(lam, fam, cgam, mam);
    switch (stage) {
        case OptStage::PerModule:   pb.buildPerModuleDefaultPipeline(pb_opt).run(m, mam); return nullptr;
        case OptStage::ThinBackend: pb.buildThinLTODefaultPipeline(pb_opt, import).run(m, mam); return nullptr;
        case OptStage::ThinPreLink: break;
    }
    pb.buildThinLTOPreLinkDefaultPipeline(pb_opt).run(m, mam);
    return std::make_unique<llvm::ModuleSummaryIndex>(
        std::move(mam.getResult<llvm::ModuleSummaryIndexAnalysis>(m)));
}

int emit_object_file(llvm::Module& m, llvm::TargetMachine& tm, const std::string& output_path) {
    std::error_code ec;
    llvm::raw_fd_ostream out(output_path, ec, llvm::sys::fs::OF_None);
    if (ec) {
        std::fprintf(stderr, "logosc: cannot open output '%s': %s\n",
                     output_path.c_str(), ec.message().c_str());
        return 1;
    }
    llvm::legacy::PassManager pass;
    if (tm.addPassesToEmitFile(pass, out, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        std::fprintf(stderr, "logosc: target cannot emit object file\n");
        return 1;
    }
    pass.run(m);
    out.flush();
    return 0;
}

// IRMover maps a source module's named struct type onto any isomorphic type of the
// destination, so an imported body can call a function through a type that differs
// from the callee's only in the names of identical layouts. LLVM then treats the call
// as indirect and never inlines it. Such a call is retyped to its callee's type; a
// value whose type changes goes through a stack slot, which SROA removes.
bool same_layout(llvm::Type* a, llvm::Type* b) {
    if (a == b) return true;
    if (auto *sa = llvm::dyn_cast<llvm::StructType>(a), *sb = llvm::dyn_cast<llvm::StructType>(b); sa && sb) {
        if (sa->isOpaque() || sb->isOpaque() || sa->isPacked() != sb->isPacked() ||
            sa->getNumElements() != sb->getNumElements())
            return false;
        for (unsigned i = 0; i < sa->getNumElements(); ++i)
            if (!same_layout(sa->getElementType(i), sb->getElementType(i))) return false;
        return true;
    }
    if (auto *aa = llvm::dyn_cast<llvm::ArrayType>(a), *ab = llvm::dyn_cast<llvm::ArrayType>(b); aa && ab)
        return aa->getNumElements() == ab->getNumElements() &&
               same_layout(aa->getElementType(), ab->getElementType());
    return false;
}

void retype_calls_to_callee(llvm::Module& m) {
    std::vector<llvm::CallInst*> calls;
    for (auto& f : m)
        for (auto& bb : f)
            for (auto& inst : bb) {
                auto* c = llvm::dyn_cast<llvm::CallInst>(&inst);
                auto* callee = c ? llvm::dyn_cast<llvm::Function>(c->getCalledOperand()) : nullptr;
                if (!callee || c->getFunctionType() == callee->getFunctionType()) continue;
                auto *have = c->getFunctionType(), *want = callee->getFunctionType();
                bool ok = have->getNumParams() == want->getNumParams() && have->isVarArg() == want->isVarArg() &&
                          same_layout(have->getReturnType(), want->getReturnType());
                for (unsigned i = 0; ok && i < have->getNumParams(); ++i)
                    ok = same_layout(have->getParamType(i), want->getParamType(i));
                if (ok) calls.push_back(c);
            }
    for (auto* c : calls) {
        auto* callee = llvm::cast<llvm::Function>(c->getCalledOperand());
        auto* want = callee->getFunctionType();
        auto& entry = c->getFunction()->getEntryBlock();
        // The slot's alignment is stated, not asked of the DataLayout (only the layout
        // oracle may ask). A slot aligned above its type is valid for any type.
        auto convert = [&](llvm::IRBuilder<>& b, llvm::Value* v, llvm::Type* to) -> llvm::Value* {
            if (v->getType() == to) return v;
            const llvm::Align a(16);
            auto* slot = new llvm::AllocaInst(to, 0, nullptr, a, "", entry.getFirstInsertionPt());
            new llvm::StoreInst(v, slot, false, a, b.GetInsertPoint());
            return new llvm::LoadInst(to, slot, "", false, a, b.GetInsertPoint());
        };
        llvm::IRBuilder<> b(c);
        std::vector<llvm::Value*> args;
        for (unsigned i = 0; i < c->arg_size(); ++i) args.push_back(convert(b, c->getArgOperand(i), want->getParamType(i)));
        auto* nc = b.CreateCall(want, callee, args);
        nc->setAttributes(c->getAttributes());
        nc->setCallingConv(c->getCallingConv());
        nc->setTailCallKind(c->getTailCallKind());
        nc->setDebugLoc(c->getDebugLoc());
        if (!c->getType()->isVoidTy()) {
            b.SetInsertPoint(c->getNextNode());
            c->replaceAllUsesWith(convert(b, nc, c->getType()));
        }
        c->eraseFromParent();
    }
}

} // namespace

// The non-local definitions of `m`, as lowered (ADR 0049 R3 P1). An
// available_externally body defines nothing. A linkonce function of an
// optimised archive is published (`.symx`), so it becomes weak_odr: the
// optimiser may no longer drop it when nothing in the module calls it.
static void collect_defined(llvm::Module& m, const LowerEmitOpts& o) {
    if (!o.defined_out) return;
    if (o.opt_level > 0)
        for (auto& f : m)
            if (!f.isDeclaration() && f.hasLinkOnceODRLinkage()) f.setLinkage(llvm::GlobalValue::WeakODRLinkage);
    for (const auto& g : m.global_values())
        if (!g.isDeclaration() && !g.hasLocalLinkage() && !g.hasAvailableExternallyLinkage())
            (llvm::isa<llvm::GlobalVariable>(g) && g.hasLinkOnceLinkage() ? o.discardable_out : o.defined_out)
                ->push_back(g.getName().str());
}

int physical_cores() {
    static const int n = [] {
#if defined(__linux__)
        std::set<std::pair<std::string, std::string>> cores;   // (package, core) of each online cpuN
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator("/sys/devices/system/cpu", ec)) {
            const std::string name = e.path().filename().string();
            if (name.size() < 4 || name.compare(0, 3, "cpu") != 0 ||
                name.find_first_not_of("0123456789", 3) != std::string::npos) continue;
            std::ifstream pk(e.path() / "topology/physical_package_id"), co(e.path() / "topology/core_id");
            std::string p, k;
            if (pk >> p && co >> k) cores.insert({p, k});
        }
        if (!cores.empty()) return int(cores.size());
#endif
        // macOS (sysctl hw.physicalcpu) and Windows (GetLogicalProcessorInformationEx) go here.
        const unsigned hw = std::thread::hardware_concurrency();
        return hw ? int(hw) : 1;
    }();
    return n;
}

int knee_workers() {
    unsigned hw = std::thread::hardware_concurrency();
    int workers = int(hw ? (hw > 2 ? hw / 2 : 1) : 4);
    if (const char* e = std::getenv("LOGOS_EMIT_WORKERS")) {
        int v = std::atoi(e);
        if (v >= 1) workers = v;
    }
    if (hw && workers > int(hw)) workers = int(hw);
    return workers;
}

int emit_workers() {
    const unsigned hw = std::thread::hardware_concurrency();
    if (!std::getenv("LOGOS_EMIT_WORKERS") && hw && jobserver::inherited()) return int(hw);
    return knee_workers();
}

void on_pool_impl(int n, int workers, const std::function<void(int)>& f) {
    std::atomic<int> next{0};
    auto run = [&] { for (int i; (i = next.fetch_add(1)) < n;) f(i); };
    const int extra = std::min(workers, n) - 1;
    if (extra <= 0) { run(); return; }
    const int cancel = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    std::vector<std::thread> pool;   // written by the acquirer only, joined after it
    // The acquirer holds no token and runs no item; samplers skip it by name. It is
    // born with the name (a thread inherits its creator's), the caller wearing it only
    // around the spawn, and a worker renames itself before its first item.
    char own[16] = "logosc";
    ::pthread_getname_np(::pthread_self(), own, sizeof own);
    ::pthread_setname_np(::pthread_self(), "logosc-jsacq");
    std::thread acquirer([&] {
        jobserver::block_signals();   // and the workers it starts inherit the mask
        while (int(pool.size()) < extra && next.load() < n) {
            const int tok = jobserver::try_acquire();
            if (tok < 0) { if (jobserver::wait(cancel)) return; continue; }
            pool.emplace_back([&run, tok] {
                ::pthread_setname_np(::pthread_self(), "logosc-jswork");
                run(); jobserver::release(tok);
            });
        }
    });
    ::pthread_setname_np(::pthread_self(), own);
    run();
    const uint64_t one = 1;
    if (cancel >= 0 && ::write(cancel, &one, sizeof one) < 0) {}
    acquirer.join();
    for (auto& t : pool) t.join();
    if (cancel >= 0) ::close(cancel);
}

int lower_and_emit_object(lir::LProgram& prog,
                           const std::string& output_path,
                           const LowerEmitOpts& opts)
{
    llvm::LLVMContext llvm_ctx;
    int rc = 0;
    auto llvm_module = lower_to_llvm_ir(prog, opts, llvm_ctx, &rc);
    if (!llvm_module) return rc;
    collect_defined(*llvm_module, opts);

    if (opts.emit_llvm) { llvm_module->print(llvm::outs(), nullptr); return 0; }
    if (opts.jit_module_out) { *opts.jit_module_out = std::move(llvm_module); return 0; }

    auto target_machine = make_target_machine(*llvm_module, opts);
    if (!target_machine) return 1;
    if (opts.opt_level > 0) optimise(*llvm_module, *target_machine, opts, OptStage::PerModule);

    // Post-optimization IR dump (counterpart to the PRE-opt --emit-llvm above).
    if (opts.emit_llvm_opt) { llvm_module->print(llvm::outs(), nullptr); return 0; }

    // SURVEY-A instrumentation (temporary, env-gated): per-LLVM-function
    // instruction count AFTER the opt pipeline — the closest cheap proxy for
    // "how much object code does this function cost". Joined offline with
    // LOGOS_DUMP_FN_FILES (symbol → source_file) to see how a per-source-file
    // split would divide the backend's work.
    if (const char* dump = std::getenv("LOGOS_DUMP_FN_SIZES")) {
        std::error_code dec;
        llvm::raw_fd_ostream df(dump, dec, llvm::sys::fs::OF_Text);
        if (!dec) {
            for (auto& f : *llvm_module) {
                if (f.isDeclaration()) continue;
                size_t n = 0;
                for (auto& bb : f) n += bb.size();
                df << f.getName() << "\t" << n << "\n";
            }
        }
    }
    return emit_object_file(*llvm_module, *target_machine, output_path);
}

struct LoweredUnits {
    std::vector<std::string> out_paths, ids;
    LowerEmitOpts opts;
    int workers = 1;
    std::vector<std::unique_ptr<llvm::LLVMContext>> ctx;
    std::vector<std::unique_ptr<llvm::Module>> mods;
};
void LoweredUnitsDeleter::operator()(LoweredUnits* u) const { delete u; }

LoweredUnitsPtr lower_codegen_units(lir::LProgram& prog, const std::vector<std::string>& out_paths,
                                    const LowerEmitOpts& opts, const std::string& module_id, int workers,
                                    const std::vector<std::string>& jit_paths) {
    const int n = int(out_paths.size());
    // The target registry is process-global: initialise it before the threads start.
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();
    LoweredUnitsPtr lu(new LoweredUnits);
    lu->out_paths = out_paths;
    lu->opts = opts;
    lu->opts.defined_out = lu->opts.discardable_out = nullptr;
    lu->workers = workers;
    lu->ids.resize(size_t(n));
    lu->ctx.resize(size_t(n));
    lu->mods.resize(size_t(n));
    std::vector<std::vector<std::string>> defined_by_unit(static_cast<size_t>(n)), discardable_by_unit(defined_by_unit);
    std::atomic<bool> failed{false};

    // A unit's id names its LLVM module and source file, so its locals' GUIDs differ
    // from another unit's, and its hash suffixes the locals ThinLTO promotes
    // (`.llvm.<hash>`). Both are functions of the module and the unit index only.
    std::vector<layout::UnitRecords> recs(static_cast<size_t>(n));
    on_pool(n, workers, [&](int i) {
        if (failed.load()) return;
        struct Records {
            explicit Records(layout::UnitRecords* u) { layout::set_unit_records(u); }
            ~Records() { layout::set_unit_records(nullptr); }
        } records(&recs[size_t(i)]);
        lu->ids[size_t(i)] = module_id + "#" + std::to_string(i);
        LowerEmitOpts u = opts;
        u.shard_index = i;
        u.shard_count = n;
        u.defined_out = opts.defined_out ? &defined_by_unit[size_t(i)] : nullptr;
        u.discardable_out = &discardable_by_unit[size_t(i)];
        auto& ctx = lu->ctx[size_t(i)] = std::make_unique<llvm::LLVMContext>();
        int rc = 0;
        auto m = lower_to_llvm_ir(prog, u, *ctx, &rc);
        if (!m) { failed.store(true); return; }
        collect_defined(*m, u);
        m->setModuleIdentifier(lu->ids[size_t(i)]);
        m->setSourceFileName(lu->ids[size_t(i)]);
        if (!jit_paths.empty()) {   // the JIT object: this unit as lowered, at -O0, no LTO
            LowerEmitOpts j = u;
            j.opt_level = 0;
            auto c = llvm::CloneModule(*m);
            auto tm = make_target_machine(*c, j);
            if (!tm || emit_object_file(*c, *tm, jit_paths[size_t(i)]) != 0) { failed.store(true); return; }
        }
        lu->mods[size_t(i)] = std::move(m);
    });
    for (auto& r : recs) {
        layout::ledger().insert(layout::ledger().end(), r.ledger.begin(), r.ledger.end());
        layout::declines().insert(layout::declines().end(), r.declines.begin(), r.declines.end());
        std::fputs(r.out.c_str(), stderr);
        if (!r.fatal.empty()) llvm::report_fatal_error(llvm::StringRef(r.fatal));
    }
    layout::end_gen_round();
    if (failed.load()) return nullptr;
    for (int i = 0; opts.defined_out && i < n; ++i) {
        auto& d = defined_by_unit[size_t(i)];
        auto& v = discardable_by_unit[size_t(i)];
        opts.defined_out->insert(opts.defined_out->end(), d.begin(), d.end());
        opts.discardable_out->insert(opts.discardable_out->end(), v.begin(), v.end());
    }
    return lu;
}

int finish_codegen_units(LoweredUnits& lu) {
    const int n = int(lu.out_paths.size());
    const auto& opts = lu.opts;
    const int workers = lu.workers;
    const auto& ids = lu.ids;
    const auto& out_paths = lu.out_paths;
    std::vector<llvm::SmallVector<char, 0>> bitcode(static_cast<size_t>(n));
    std::atomic<bool> failed{false};

    // 1. Each unit: the ThinLTO prelink pipeline, bitcode with its summary.
    on_pool(n, workers, [&](int i) {
        if (failed.load()) return;
        auto& m = lu.mods[size_t(i)];
        auto tm = make_target_machine(*m, opts);
        if (!tm) { failed.store(true); return; }
        auto summary = optimise(*m, *tm, opts, OptStage::ThinPreLink);
        llvm::raw_svector_ostream os(bitcode[size_t(i)]);
        llvm::WriteBitcodeToFile(*m, os, false, summary.get());
        m.reset();
        lu.ctx[size_t(i)].reset();
    });
    if (failed.load()) return 1;

    // 2. The combined index: one prevailing copy per symbol (the lowest unit's), the
    //    import lists, and promotion of the locals an import reaches. Every external
    //    symbol is a root and stays external (ADR 0049 D3): nothing is internalized.
    llvm::ModuleSummaryIndex index(/*HaveGVs=*/false);
    std::vector<llvm::BitcodeModule> bms;
    for (int i = 0; i < n; ++i) {
        llvm::MemoryBufferRef ref(llvm::StringRef(bitcode[size_t(i)].data(), bitcode[size_t(i)].size()),
                                  ids[size_t(i)]);
        auto bml = llvm::getBitcodeModuleList(ref);
        if (!bml || bml->size() != 1) {
            if (!bml) llvm::consumeError(bml.takeError());
            return 1;
        }
        auto* bm = &bml->front();
        auto digest = llvm::SHA1::hash(llvm::arrayRefFromStringRef(ids[size_t(i)]));
        llvm::ModuleHash h{};
        for (size_t w = 0; w < h.size(); ++w)
            h[w] = uint32_t(digest[4 * w]) << 24 | uint32_t(digest[4 * w + 1]) << 16 |
                   uint32_t(digest[4 * w + 2]) << 8 | uint32_t(digest[4 * w + 3]);
        index.addModule(ids[size_t(i)], h);
        if (auto e = bm->readSummary(index, ids[size_t(i)])) {
            llvm::consumeError(std::move(e));
            return 1;
        }
        bms.push_back(*bm);
    }
    llvm::DenseMap<llvm::StringRef, llvm::GVSummaryMapTy> defined;
    index.collectDefinedGVSummariesPerModule(defined);
    llvm::DenseMap<llvm::GlobalValue::GUID, llvm::StringRef> prevailing;
    for (int i = 0; i < n; ++i)
        if (auto d = defined.find(llvm::StringRef(ids[size_t(i)])); d != defined.end())
            for (auto& [guid, s] : d->second)
                if (!llvm::GlobalValue::isLocalLinkage(s->linkage())) prevailing.try_emplace(guid, s->modulePath());
    llvm::DenseSet<llvm::GlobalValue::GUID> roots;
    for (auto& [guid, mod] : prevailing) roots.insert(guid);
    auto is_prevailing = [&](llvm::GlobalValue::GUID g, const llvm::GlobalValueSummary* s) {
        auto it = prevailing.find(g);
        return it == prevailing.end() || it->second == s->modulePath();
    };
    llvm::computeDeadSymbolsWithConstProp(
        index, roots,
        [&](llvm::GlobalValue::GUID g) {
            return prevailing.count(g) ? llvm::PrevailingType::Yes : llvm::PrevailingType::Unknown;
        },
        /*ImportEnabled=*/true);
    llvm::thinLTOResolvePrevailingInIndex(llvm::lto::Config(), index, is_prevailing,
                                          [](llvm::StringRef, llvm::GlobalValue::GUID,
                                             llvm::GlobalValue::LinkageTypes) {},
                                          roots);
    llvm::FunctionImporter::ImportListsTy imports{static_cast<size_t>(n)};
    llvm::DenseMap<llvm::StringRef, llvm::FunctionImporter::ExportSetTy> exports;
    llvm::ComputeCrossModuleImport(index, defined, is_prevailing, imports, exports);
    llvm::thinLTOInternalizeAndPromoteInIndex(
        index,
        [&](llvm::StringRef mod, llvm::ValueInfo vi) {
            if (roots.count(vi.getGUID())) return true;
            auto e = exports.find(mod);
            return e != exports.end() && e->second.contains(vi);
        },
        is_prevailing);

    // 3. Each unit: promote, import from the others, the ThinLTO backend pipeline,
    //    codegen. The index is shared read-only.
    std::map<llvm::StringRef, int> unit_of;
    for (int i = 0; i < n; ++i) unit_of[ids[size_t(i)]] = i;
    on_pool(n, workers, [&](int i) {
        if (failed.load()) return;
        llvm::LLVMContext ctx;
        auto fail = [&](llvm::Error e) {
            std::fprintf(stderr, "logosc: codegen unit %d/%d: %s\n", i, n,
                         llvm::toString(std::move(e)).c_str());
            failed.store(true);
        };
        auto m = bms[size_t(i)].parseModule(ctx);
        if (!m) return fail(m.takeError());
        auto tm = make_target_machine(**m, opts);
        if (!tm) { failed.store(true); return; }
        // As LTOBackend for a PIC ELF object: an imported declaration may be preempted.
        const bool clear_dso_local = true;
        llvm::renameModuleForThinLTO(**m, index, clear_dso_local);
        static const llvm::GVSummaryMapTy none;
        auto d = defined.find(llvm::StringRef(ids[size_t(i)]));
        llvm::thinLTOFinalizeInModule(**m, d == defined.end() ? none : d->second, /*PropagateAttrs=*/true);
        auto loader = [&](llvm::StringRef id) {
            return bms[size_t(unit_of.at(id))].getLazyModule(ctx, /*ShouldLazyLoadMetadata=*/true,
                                                              /*IsImporting=*/true);
        };
        llvm::FunctionImporter importer(index, loader, clear_dso_local);
        if (auto r = importer.importFunctions(**m, imports.lookup(ids[size_t(i)])); !r)
            return fail(r.takeError());
        retype_calls_to_callee(**m);
        optimise(**m, *tm, opts, OptStage::ThinBackend, &index);
        if (emit_object_file(**m, *tm, out_paths[size_t(i)]) != 0) failed.store(true);
    });
    return failed.load() ? 1 : 0;
}

} // namespace logos::compiler
