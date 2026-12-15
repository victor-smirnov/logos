// Logos project — https://github.com/victor-smirnov/logos

#include <logos/jit/jit.hpp>

#include <llvm/ExecutionEngine/Orc/AbsoluteSymbols.h>
#include <llvm/ExecutionEngine/Orc/CoreContainers.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/MapperJITLinkMemoryManager.h>
#include <llvm/ExecutionEngine/Orc/MemoryMapper.h>
#include <llvm/ExecutionEngine/Orc/ObjectLinkingLayer.h>
#include <llvm/ExecutionEngine/Orc/ObjectFileInterface.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/DynamicLibrary.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/ExecutionEngine/Orc/CompileUtils.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Object/Archive.h>
#include <llvm/ADT/DenseSet.h>

#include <cstdio>
#include <functional>
#include <cstdlib>

namespace logos::jit {

namespace {

using IfaceFn = std::function<llvm::Expected<llvm::orc::MaterializationUnit::Interface>(
    llvm::orc::ExecutionSession&, llvm::MemoryBufferRef)>;

// A static archive as a definition generator: a lookup adds the members that
// define the requested symbols. It replaces llvm::orc::StaticLibraryDefinitionGenerator
// (LLVM 20), whose tryToGenerate dedups those members in a DenseSet keyed by
// each member's contents, re-hashing a whole object file per requested symbol.
// Members are keyed by address here.
class ArchiveGenerator : public llvm::orc::DefinitionGenerator {
public:
    static llvm::Expected<std::unique_ptr<ArchiveGenerator>>
    load(llvm::orc::ObjectLayer& layer, const char* path, IfaceFn iface) {
        auto file = llvm::MemoryBuffer::getFile(path, /*IsText=*/false,
                                                /*RequiresNullTerminator=*/false);
        if (!file) return llvm::createFileError(path, file.getError());
        auto ar = llvm::object::Archive::create((*file)->getMemBufferRef());
        if (!ar) return ar.takeError();
        std::unique_ptr<ArchiveGenerator> g(new ArchiveGenerator(layer, std::move(iface)));
        g->file_ = std::move(*file);
        g->ar_ = std::move(*ar);
        for (const auto& sym : g->ar_->symbols()) {
            auto member = sym.getMember();
            if (!member) return member.takeError();
            auto ref = member->getMemoryBufferRef();
            if (!ref) return ref.takeError();
            g->members_[layer.getExecutionSession().intern(sym.getName())] = *ref;
        }
        return std::move(g);
    }

    llvm::Error tryToGenerate(llvm::orc::LookupState&, llvm::orc::LookupKind,
                              llvm::orc::JITDylib& jd, llvm::orc::JITDylibLookupFlags,
                              const llvm::orc::SymbolLookupSet& wanted) override {
        // A member is added once per JITDylib, across lookups.
        std::vector<llvm::MemoryBufferRef> add;
        for (const auto& kv : wanted) {
            auto it = members_.find(kv.first);
            if (it == members_.end()) continue;
            if (added_.insert(it->second.getBufferStart()).second) add.push_back(it->second);
        }
        for (const auto& ref : add) {
            auto buf = llvm::MemoryBuffer::getMemBuffer(ref, /*RequiresNullTerminator=*/false);
            auto iface = iface_(layer_.getExecutionSession(), buf->getMemBufferRef());
            if (!iface) return iface.takeError();
            if (auto e = layer_.add(jd, std::move(buf), std::move(*iface))) return e;
        }
        return llvm::Error::success();
    }

private:
    ArchiveGenerator(llvm::orc::ObjectLayer& layer, IfaceFn iface)
        : layer_(layer), iface_(std::move(iface)) {}
    llvm::orc::ObjectLayer& layer_;
    IfaceFn iface_;
    std::unique_ptr<llvm::MemoryBuffer> file_;
    std::unique_ptr<llvm::object::Archive> ar_;
    llvm::DenseMap<llvm::orc::SymbolStringPtr, llvm::MemoryBufferRef> members_;
    llvm::DenseSet<const char*> added_;
};

} // namespace


struct Jit::Impl {
    std::unique_ptr<llvm::orc::LLJIT> lljit;
};

Jit::Jit() : impl_(std::make_unique<Impl>()) {}
Jit::~Jit() = default;
Jit::Jit(Jit&&) noexcept = default;
Jit& Jit::operator=(Jit&&) noexcept = default;

static std::string take_err(llvm::Error e) {
    std::string s;
    llvm::handleAllErrors(std::move(e), [&](const llvm::ErrorInfoBase& eib) {
        if (!s.empty()) s += "; ";
        s += eib.message();
    });
    return s;
}

bool Jit::init() {
    // Idempotent target init — safe to call multiple times.
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();   // inline asm (asm!) is parsed by the object streamer

    llvm::orc::LLJITBuilder builder;
    {
        // The compiler is replaced UNCONDITIONALLY. It used to be installed only
        // alongside an object cache, so disabling the cache silently restored
        // the default -O2-equivalent codegen level — and the measurement meant
        // to prove the level mattered used exactly that flag to "clean" the
        // conditions, saw no change, and was believed for a round.
        builder.setCompileFunctionCreator(
            [](llvm::orc::JITTargetMachineBuilder JTMB)
                -> llvm::Expected<std::unique_ptr<llvm::orc::IRCompileLayer::IRCompiler>> {
                // ⚠ THE METAPROGRAM RUNS ONCE, FOR 0 ms. MEASURED.
                // LLJIT defaults to the TargetMachine's -O2-equivalent codegen,
                // and this module's cost is concentrated in a few ENORMOUS
                // generated functions — one 71 KB table constructor, one 54 KB
                // renderer, one 21 KB params builder are together half of all
                // the code the closure contains. Optimising them is spending
                // minutes to make something faster that executes for zero
                // milliseconds and is then thrown away. Compile-time is the only
                // thing that matters for a compile-time-only module, so the
                // codegen level is set accordingly.
                if (const char* o = std::getenv("LOGOS_METAJIT_OPT");
                    o && o[0] == '2')
                    JTMB.setCodeGenOptLevel(llvm::CodeGenOptLevel::Default);
                else
                    JTMB.setCodeGenOptLevel(llvm::CodeGenOptLevel::None);
                auto tm = JTMB.createTargetMachine();
                if (!tm) return tm.takeError();
                return std::make_unique<llvm::orc::TMOwningSimpleCompiler>(
                    std::move(*tm));
            });
    }
    // ONE address-space reservation for every graph. The layer archives are
    // small-code-model objects whose duplicate copies are marked Weak (see
    // add_static_archive): an edge to a symbol its own graph defines gets no
    // stub, yet the weak may resolve to another archive's copy — and with the
    // default allocator each graph is its own mmap, which can land 2 GiB+
    // away, out of reach of a rel32 branch ("relocation target ... is out of
    // range of BranchPCRel32 fixup"; seen under load, gone on rerun). The
    // layer archives total ~70 MB, so 1 GiB keeps every graph in range.
    builder.setObjectLinkingLayerCreator(
        [](llvm::orc::ExecutionSession& es, const llvm::Triple&)
            -> llvm::Expected<std::unique_ptr<llvm::orc::ObjectLayer>> {
            auto mm = llvm::orc::MapperJITLinkMemoryManager::CreateWithMapper<
                llvm::orc::InProcessMemoryMapper>(size_t(1) << 30);
            if (!mm) return mm.takeError();
            // LLJIT adds its own eh-frame plugin to an ObjectLinkingLayer.
            return std::make_unique<llvm::orc::ObjectLinkingLayer>(es, std::move(*mm));
        });
    auto jit = builder.create();
    if (!jit) {
        last_err_ = take_err(jit.takeError());
        return false;
    }
    impl_->lljit = std::move(*jit);
    return true;
}

bool Jit::add_module(std::unique_ptr<llvm::Module>      mod,
                     std::unique_ptr<llvm::LLVMContext> ctx) {
    if (!impl_->lljit) { last_err_ = "Jit::init not called"; return false; }
    llvm::orc::ThreadSafeModule tsm(std::move(mod), std::move(ctx));
    if (auto err = impl_->lljit->addIRModule(std::move(tsm))) {
        last_err_ = take_err(std::move(err));
        return false;
    }
    return true;
}

bool Jit::define_symbol(std::string_view name, void* addr) {
    if (!impl_->lljit) { last_err_ = "Jit::init not called"; return false; }
    auto& jd = impl_->lljit->getMainJITDylib();
    llvm::orc::SymbolMap syms;
    syms[impl_->lljit->mangleAndIntern(llvm::StringRef(name.data(), name.size()))] = {
        llvm::orc::ExecutorAddr::fromPtr(addr),
        llvm::JITSymbolFlags::Exported | llvm::JITSymbolFlags::Callable,
    };
    if (auto err = jd.define(llvm::orc::absoluteSymbols(std::move(syms)))) {
        last_err_ = take_err(std::move(err));
        return false;
    }
    return true;
}

bool Jit::add_static_archive(std::string_view path) {
    if (!impl_->lljit) { last_err_ = "Jit::init not called"; return false; }
    auto& jd = impl_->lljit->getMainJITDylib();
    std::string p(path);
    // Tier-agnostic metacall: the layer archives legitimately carry duplicate
    // copies of the same symbol — a lower layer (e.g. logos-lcm) codegens an
    // ast_only metaprog generic, and a higher layer (logos-std) that uses it via
    // a derive/mapping re-instantiates the SAME generic into its own object (the
    // ast_only body is absent from the lower layer's binary index, so mono can't
    // reference it and re-instantiates). Loading several of these archives into
    // one JITDylib then hits "Duplicate definition". The duplicates are benign
    // (identical code), so mark every static-archive symbol Weak: ORC keeps one
    // definition and drops the rest instead of erroring. This makes the metacall
    // robust to WHICH tier metaprog (or any shared generic) lives in.
    auto weak_iface = [](llvm::orc::ExecutionSession& es,
                         llvm::MemoryBufferRef buf)
        -> llvm::Expected<llvm::orc::MaterializationUnit::Interface> {
        auto iface = llvm::orc::getObjectFileInterface(es, buf);
        if (!iface) return iface.takeError();
        for (auto& kv : iface->SymbolFlags)
            kv.second |= llvm::JITSymbolFlags::Weak;
        return iface;
    };
    auto gen = ArchiveGenerator::load(impl_->lljit->getObjLinkingLayer(), p.c_str(),
                                      std::move(weak_iface));
    if (!gen) {
        last_err_ = take_err(gen.takeError());
        return false;
    }
    jd.addGenerator(std::move(*gen));
    return true;
}

bool Jit::enable_process_symbols() {
    if (!impl_->lljit) { last_err_ = "Jit::init not called"; return false; }
    auto& jd = impl_->lljit->getMainJITDylib();
    // The Logos metaprog JIT loads stdlib runtime objects that reference
    // io_uring (thread_uring.c). On distros that bundle a STATIC liburing.a it
    // is loaded into the JIT via add_static_archive; where only the shared
    // liburing.so exists (e.g. Fedora) there is no archive to load, so make
    // its symbols visible to the process-symbol generator below by loading the
    // shared library permanently. Best-effort: harmless/no-op where absent or
    // already resolved.
    llvm::sys::DynamicLibrary::LoadLibraryPermanently("liburing.so.2");
    auto gen = llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(
        impl_->lljit->getDataLayout().getGlobalPrefix());
    if (!gen) {
        last_err_ = take_err(gen.takeError());
        return false;
    }
    jd.addGenerator(std::move(*gen));
    return true;
}

void* Jit::lookup(std::string_view name) {
    if (!impl_->lljit) { last_err_ = "Jit::init not called"; return nullptr; }
    auto sym = impl_->lljit->lookup(llvm::StringRef(name.data(), name.size()));
    if (!sym) {
        last_err_ = take_err(sym.takeError());
        return nullptr;
    }
    return reinterpret_cast<void*>(sym->getValue());
}

} // namespace logos::jit
