// SPDX-License-Identifier: GPL-2.0-or-later
// guest_cpu.h on ARM64 hosts: guest code runs on an embedded FEXCore.
// Adapted from uncharted-android's src/guest_cpu_fex.cpp (GPL-2.0-or-later), itself modeled on Bachata S4's
// src/core/fex/fex_guest_engine.cpp (MIT, github.com/zenithblue-oss/shadps4-arm64).
//
// Guest -> host: every host function gets a 16-byte x86 veneer
//     mov r10, rcx ; mov eax, <id> ; syscall ; ret
// FEX leaves the JIT on the syscall (Syscalls::HandleSyscall), the host function runs with the SysV arguments
// moved to AAPCS64 registers (x0..x7 <- rdi rsi rdx rcx r8 r9 [rsp+8] [rsp+16], d0..d7 <- xmm0..7), and its
// x0/x1/d0/d1 become rax/rdx/xmm0/xmm1.
// Host -> guest: ExecuteThread up to a hlt (outermost call on a host thread) or HandleCallback (nested).
#include "guest_cpu.h"
#include "guest_cpu_stop.h"

#include "Common/Config.h"
#include "Common/HostFeatures.h"
#include <FEXCore/Config/Config.h>
#include <FEXCore/Core/Context.h>
#include <FEXCore/Core/CoreState.h>
#include <FEXCore/Core/SignalDelegator.h>
#include <FEXCore/Core/X86Enums.h>
#include <FEXCore/Debug/InternalThreadState.h>
#include <FEXCore/HLE/SyscallHandler.h>
#include <FEXCore/Utils/ArchHelpers/Arm64.h>
#include <FEXCore/Utils/SignalScopeGuards.h>

#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>

extern char** environ;

namespace {

using FEXCore::X86State::REG_RAX;
using FEXCore::X86State::REG_RCX;
using FEXCore::X86State::REG_RDX;
using FEXCore::X86State::REG_RSI;
using FEXCore::X86State::REG_RDI;
using FEXCore::X86State::REG_RSP;
using FEXCore::X86State::REG_R8;
using FEXCore::X86State::REG_R9;
using FEXCore::X86State::REG_R10;

constexpr size_t kVeneerSize = 16;
constexpr size_t kVeneerRetOffset = 10; // the ret after `syscall`
constexpr size_t kChunk = 64 * 1024;
constexpr size_t kVeneerSpace = 64ull << 20;
constexpr size_t kTempStack = 1 << 20;
constexpr size_t kCallRetSize = FEXCore::Core::InternalThreadState::CALLRET_STACK_SIZE;
constexpr size_t kCallRetGuard = 4096;
constexpr int kCallRetSpRegister = 25; // FEX REG_CALLRET_SP on non-EC ARM64
constexpr uint64_t kEnosys = static_cast<uint64_t>(-ENOSYS);

struct HostFunction {
  const void* fn;
  const char* name;
  uintptr_t veneer;
};

std::mutex g_functions_mutex;
std::vector<HostFunction> g_functions; // id = index
uint8_t* g_veneer_space = nullptr;
size_t g_veneer_space_used = 0;
uint8_t* g_chunk = nullptr;
size_t g_chunk_used = kChunk;

FEXCore::Context::Context* g_context = nullptr;
FEXCore::HostFeatures g_features {};
uintptr_t g_exit_hlt = 0;        // the outermost guest_call returns to this hlt
uintptr_t g_callback_return = 0; // FEX CALLBACKRET: nested calls return here

uintptr_t AllocateVeneer(uint32_t id) {
  if (g_chunk_used + kVeneerSize > kChunk) {
    if (g_veneer_space_used + kChunk > kVeneerSpace) return 0;
    g_chunk = g_veneer_space + g_veneer_space_used;
    g_veneer_space_used += kChunk;
    g_chunk_used = 0;
    if (mprotect(g_chunk, kChunk, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 0;
  }
  uint8_t* code = g_chunk + g_chunk_used;
  g_chunk_used += kVeneerSize;
  const uint8_t bytes[kVeneerSize] = {0x49, 0x89, 0xca,                                         // mov r10, rcx
                                      0xb8, uint8_t(id), uint8_t(id >> 8), uint8_t(id >> 16), uint8_t(id >> 24), // mov eax, id
                                      0x0f, 0x05,                                               // syscall
                                      0xc3,                                                     // ret
                                      0xcc, 0xcc, 0xcc, 0xcc, 0xcc};
  std::memcpy(code, bytes, sizeof(bytes));
  __builtin___clear_cache(reinterpret_cast<char*>(code), reinterpret_cast<char*>(code + kVeneerSize));
  return reinterpret_cast<uintptr_t>(code);
}

} // namespace

// dcp_call_host(fn, x[8], d[8], out[4], stack[8]): x0..x7 = x[], d0..d7 = d[], out = {x0, x1, d0, d1};
// stack[] = integer arguments past the eighth, which AAPCS64 passes on the stack.
extern "C" void dcp_call_host(const void* fn, const uint64_t* x, const uint64_t* d, uint64_t* out, const uint64_t* stack);
asm(R"(
  .text
  .globl dcp_call_host
  .type dcp_call_host, %function
dcp_call_host:
  stp x29, x30, [sp, #-32]!
  mov x29, sp
  str x19, [sp, #16]
  sub sp, sp, #64
  ldp x9, x10, [x4]
  stp x9, x10, [sp]
  ldp x9, x10, [x4, #16]
  stp x9, x10, [sp, #16]
  ldp x9, x10, [x4, #32]
  stp x9, x10, [sp, #32]
  ldp x9, x10, [x4, #48]
  stp x9, x10, [sp, #48]
  mov x16, x0
  mov x19, x3
  ldp d0, d1, [x2]
  ldp d2, d3, [x2, #16]
  ldp d4, d5, [x2, #32]
  ldp d6, d7, [x2, #48]
  mov x17, x1
  ldp x0, x1, [x17]
  ldp x2, x3, [x17, #16]
  ldp x4, x5, [x17, #32]
  ldp x6, x7, [x17, #48]
  blr x16
  stp x0, x1, [x19]
  stp d0, d1, [x19, #16]
  add sp, sp, #64
  ldr x19, [sp, #16]
  ldp x29, x30, [sp], #32
  ret
  .size dcp_call_host, .-dcp_call_host
)");

namespace {

class GuestSegments {
public:
  void Initialize(FEXCore::Core::CPUState& state) {
    state.segment_arrays[FEXCore::Core::CPUState::SEGMENT_ARRAY_INDEX_GDT] = gdt.data();
    state.segment_arrays[FEXCore::Core::CPUState::SEGMENT_ARRAY_INDEX_LDT] = gdt.data();
    state.cs_idx = FEXCore::Core::CPUState::DEFAULT_USER_CS << 3;
    auto* cs = FEXCore::Core::CPUState::GetSegmentFromIndex(state, state.cs_idx);
    FEXCore::Core::CPUState::SetGDTBase(cs, 0);
    FEXCore::Core::CPUState::SetGDTLimit(cs, 0xF'FFFFU);
    state.cs_cached = FEXCore::Core::CPUState::CalculateGDTBase(*cs);
    cs->L = 1;
    cs->D = 0;
  }

private:
  std::array<FEXCore::Core::CPUState::gdt_segment, 32> gdt {};
};

struct HostThread {
  FEXCore::Core::InternalThreadState* fex = nullptr;
  GuestSegments* segments = nullptr;
  uint8_t* callret = nullptr; // usable call-return stack, a guard page on each side
  void* own_stack = nullptr;
  uint64_t gs_base = 0;
  uint8_t* stack_top = nullptr;
  int depth = 0;                                     // guest code running below this host frame
  uint64_t outer_exit_rsp = 0;                       // expected RSP when the outermost call returns to g_exit_hlt
  uint64_t callback_rsp = 0;                         // innermost nested call: where FEX stored its callback return
  FEXCore::Core::CpuStateFrame* hle_frame = nullptr; // inside a host function the guest called
  uint32_t hle_id = 0;
  bool hle_replaced = false;
  bool left_early = false; // guest_cpu_return_now abandoned the guest frames of this outermost call
  bool has_fault = false;
  GuestFault fault {};
  GuestContext fault_ctx {};
};
thread_local HostThread t_host;
std::atomic<bool> g_halted {false};
std::atomic<uint64_t> g_contexts_created {0}, g_contexts_destroyed {0}, g_callret_unbalanced {0}, g_callret_recentred {0};

// The call-return stack only predicts returns: FEX pops an entry on every guest ret and checks it against the real return
// address. Each host entry pushes the empty entry its final ret pops, as FEX's ExecuteJITCallback does for nested calls,
// so balanced guest code leaves it where it started. The guard pages catch guest code that is not balanced.
uint64_t CallRetHome(const HostThread& t) { return reinterpret_cast<uint64_t>(t.callret) + kCallRetSize / 4; }

uint64_t PushEmptyCallRet(uint64_t callret_sp) {
  const uint64_t top = callret_sp - 16;
  std::memset(reinterpret_cast<void*>(top), 0, 16);
  return top;
}

uint8_t* MapCallRetStack() {
  void* region = mmap(nullptr, kCallRetSize + 2 * kCallRetGuard, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (region == MAP_FAILED) return nullptr;
  uint8_t* stack = static_cast<uint8_t*>(region) + kCallRetGuard;
  if (mprotect(stack, kCallRetSize, PROT_READ | PROT_WRITE) != 0) {
    munmap(region, kCallRetSize + 2 * kCallRetGuard);
    return nullptr;
  }
  return stack;
}

void UnmapCallRetStack(uint8_t* stack) {
  if (stack) munmap(stack - kCallRetGuard, kCallRetSize + 2 * kCallRetGuard);
}

bool InCallRetGuard(const HostThread& t, uintptr_t address) {
  if (!t.callret) return false;
  const auto base = reinterpret_cast<uintptr_t>(t.callret);
  return (address >= base - kCallRetGuard && address < base) ||
         (address >= base + kCallRetSize && address < base + kCallRetSize + kCallRetGuard);
}

// The JIT reaches the stack only through 64-bit LDP/STP with x25 as base; any other access to a guard page is a real fault.
bool IsCallRetAccess(uint32_t instruction) {
  return (instruction & 0xfc000000u) == 0xa8000000u && ((instruction >> 5) & 31u) == kCallRetSpRegister;
}

// Makes the veneer's ret leave the current guest level: a nested callback returns to its host caller through FEX's
// CALLBACKRET, the outermost call reaches the exit stub.
bool LeaveGuestLevel(HostThread& t, FEXCore::Core::CPUState& st, uint64_t retval) {
  uint64_t slot;
  uintptr_t target;
  if (t.depth > 1 && t.callback_rsp) {
    slot = t.callback_rsp;
    target = g_callback_return;
  } else if (t.outer_exit_rsp) {
    slot = t.outer_exit_rsp - 8;
    target = g_exit_hlt;
  } else {
    return false;
  }
  st.gregs[REG_RAX] = retval;
  st.gregs[REG_RSP] = slot;
  std::memcpy(reinterpret_cast<void*>(slot), &target, 8);
  return true;
}

class Syscalls final : public FEXCore::HLE::SyscallHandler {
public:
  Syscalls() { OSABI = FEXCore::HLE::SyscallOSABI::OS_GENERIC; }

  uint64_t HandleSyscall(FEXCore::Core::CpuStateFrame* frame, FEXCore::HLE::SyscallArguments*) override {
    auto& st = frame->State;
    if (g_halted.load(std::memory_order_acquire) && LeaveGuestLevel(t_host, st, 0)) return 0;
    const uint32_t id = static_cast<uint32_t>(st.gregs[REG_RAX]);
    HostFunction f {};
    {
      std::scoped_lock lock {g_functions_mutex};
      if (id < g_functions.size()) f = g_functions[id];
    }
    if (!f.fn) {
      // A raw syscall outside a veneer: PS4 services are imports, never Linux syscalls.
      std::fprintf(stderr, "Guest CPU (FEX): raw syscall %u at guest rip %#llx refused\n", id,
                   static_cast<unsigned long long>(st.rip));
      st.gregs[REG_RAX] = kEnosys;
      return kEnosys;
    }
    uint64_t x[8], d[8], out[4], stack[8];
    const uint64_t rsp = st.gregs[REG_RSP]; // [rsp] = the veneer call's return address
    x[0] = st.gregs[REG_RDI]; x[1] = st.gregs[REG_RSI]; x[2] = st.gregs[REG_RDX]; x[3] = st.gregs[REG_R10];
    x[4] = st.gregs[REG_R8]; x[5] = st.gregs[REG_R9];
    std::memcpy(&x[6], reinterpret_cast<const void*>(rsp + 8), 2 * sizeof(uint64_t));
    std::memcpy(stack, reinterpret_cast<const void*>(rsp + 8 + 16), sizeof(stack));
    for (int i = 0; i < 8; ++i) d[i] = st.xmm.sse.data[i][0];

    HostThread& t = t_host;
    auto* const saved_frame = t.hle_frame;
    const uint32_t saved_id = t.hle_id;
    const bool saved_replaced = t.hle_replaced;
    t.hle_frame = frame; t.hle_id = id; t.hle_replaced = false;
    dcp_call_host(f.fn, x, d, out, stack);
    const bool replaced = t.hle_replaced;
    t.hle_frame = saved_frame; t.hle_id = saved_id; t.hle_replaced = saved_replaced;
    // Halted during the call: the guest must not consume its result.
    if (g_halted.load(std::memory_order_acquire) && LeaveGuestLevel(t, st, 0)) return 0;
    if (replaced) return st.gregs[REG_RAX]; // guest_context_set wrote the whole state

    st.gregs[REG_RDX] = out[1];
    st.xmm.sse.data[0][0] = out[2];
    st.xmm.sse.data[1][0] = out[3];
    st.gregs[REG_RAX] = out[0];
    return out[0];
  }

  FEXCore::HLE::ExecutableRangeInfo QueryGuestExecutableRange(FEXCore::Core::InternalThreadState*, uint64_t) override {
    // The whole address space: the image, veneers, hook stubs. Code is patched before it first runs;
    // later changes go through guest_cpu_invalidate_code.
    return {0, std::numeric_limits<uint64_t>::max(), true};
  }

  std::optional<FEXCore::ExecutableFileSectionInfo> LookupExecutableFileSection(FEXCore::Core::InternalThreadState*,
                                                                                uint64_t) override {
    // No guest address is backed by an executable file the translator may cache or name: its callers (code cache,
    // code map, JIT naming) are not configured, and they accept nullopt as for anonymous mappings. A loader that
    // enables a persistent code cache must return the module's file info and section range here.
    return std::nullopt;
  }
};

class Signals final : public FEXCore::SignalDelegator {
public:
  uintptr_t GetThunkCallbackRET() const override { return g_callback_return; }
};

Syscalls* g_syscalls = nullptr;
Signals* g_signals = nullptr;
std::atomic<int> g_init_state {0}; // 0 not tried, 1 ready, -1 failed
std::mutex g_init_mutex;
char g_init_error[256] = "";

bool EnsureThread() {
  HostThread& t = t_host;
  if (t.fex) return true;
  if (!t.stack_top) {
    // A host thread the guest did not create: a private guest stack.
    void* stack = mmap(nullptr, kTempStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack == MAP_FAILED) return false;
    t.own_stack = stack;
    t.stack_top = static_cast<uint8_t*>(stack) + kTempStack;
  }
  // Mapped before the FEX thread exists: a thread without its call-return stack must not run guest code.
  if (!t.callret && !(t.callret = MapCallRetStack())) return false;
  t.fex = g_context->CreateThread(0, reinterpret_cast<uint64_t>(t.stack_top) - 16);
  if (!t.fex) return false;
  g_contexts_created.fetch_add(1, std::memory_order_relaxed);
  t.fex->CallRetStackBase = t.callret;
  auto& state = t.fex->CurrentFrame->State;
  state.callret_sp = CallRetHome(t);
  t.segments = new GuestSegments;
  t.segments->Initialize(state);
  // The eboot reads its TCB through gs (boot image fs:[0] loads rewritten to gs:[0]); modules may still use fs.
  state.gs_cached = state.fs_cached = t.gs_base;
  state.mxcsr = 0x9fc0; // PS4 default: flush to zero, denormals are zero
  state.FCW = 0x037f;
  return true;
}

// ExecuteThread returns through FEX's fault path for the exit stub's hlt and for every guest trap; a trap in nested
// guest code also unwinds straight to here (ExecuteJITCallback keeps the outermost ReturningStackLocation).
bool NoteGuestStop(HostThread& t, uint64_t exit_rsp) {
  auto& data = t.fex->CurrentFrame->SynchronousFaultData;
  const auto& st = t.fex->CurrentFrame->State;
  GuestStop stop {};
  stop.exception = data.FaultToTopAndGeneratedException;
  stop.trap = data.TrapNo;
  stop.error = data.err_code;
  stop.rip = st.rip;
  stop.rsp = st.gregs[REG_RSP];
  // FEX decoded the instruction at rip just before the trap, so it is readable.
  stop.opcode = stop.exception ? *reinterpret_cast<const volatile uint8_t*>(st.rip) : -1;
  data.FaultToTopAndGeneratedException = false;
  t.depth = 0;
  t.outer_exit_rsp = 0;
  t.callback_rsp = 0;
  t.hle_frame = nullptr;
  t.hle_id = 0;
  t.hle_replaced = false;
  if (guest_stop_is_return(&stop, g_exit_hlt, exit_rsp)) return true;
  if (!t.has_fault) {
    t.has_fault = true;
    t.fault = guest_stop_fault(&stop, g_exit_hlt);
    std::memcpy(t.fault_ctx.gpr, st.gregs, sizeof(t.fault_ctx.gpr));
    t.fault_ctx.rip = st.rip;
    t.fault_ctx.mxcsr = st.mxcsr;
    t.fault_ctx.fcw = st.FCW;
  }
  std::fprintf(stderr, "Guest CPU (FEX): guest stop %#x (error %#x) at guest rip %#llx, rsp %#llx (exit %#llx)\n",
               t.fault.trap, t.fault.error, static_cast<unsigned long long>(st.rip),
               static_cast<unsigned long long>(stop.rsp), static_cast<unsigned long long>(exit_rsp));
  return false;
}

struct CallArgs {
  const uint64_t* args;
  unsigned count;
  const uint64_t* xmm;
  unsigned xmm_count;
};

// SysV: six integer arguments in registers, the rest at [entry rsp + 8] upwards; floats in xmm0.. by bit pattern.
void SetArguments(FEXCore::Core::CPUState& state, const CallArgs& call, uint64_t entry_rsp) {
  static constexpr int regs[6] = {REG_RDI, REG_RSI, REG_RDX, REG_RCX, REG_R8, REG_R9};
  for (unsigned i = 0; i < call.count && i < 6; ++i) state.gregs[regs[i]] = call.args[i];
  for (unsigned i = 6; i < call.count; ++i)
    std::memcpy(reinterpret_cast<void*>(entry_rsp + 8 * (i - 5)), &call.args[i], 8);
  for (unsigned i = 0; i < call.xmm_count; ++i) {
    state.xmm.sse.data[i][0] = call.xmm[i];
    state.xmm.sse.data[i][1] = 0;
  }
}

bool ValidCall(const CallArgs& call) {
  return call.count <= GUEST_CALL_MAX_ARGS && call.xmm_count <= GUEST_CALL_MAX_XMM && (call.args || !call.count) &&
         (call.xmm || !call.xmm_count);
}

uint64_t CallOutermost(uintptr_t entry, const CallArgs& call, uint64_t rsp_top) {
  HostThread& t = t_host;
  auto& state = t.fex->CurrentFrame->State;
  // Leave 256 bytes below rsp_top: room for the stack arguments, and HandleSyscall's 80-byte stack-argument read stays
  // inside mapped stack memory.
  uint64_t rsp = ((rsp_top - 256) & ~uint64_t(15)) - 8;
  t.outer_exit_rsp = rsp + 8;
  std::memcpy(reinterpret_cast<void*>(rsp), &g_exit_hlt, 8); // return address: hlt
  SetArguments(state, call, rsp);
  state.gregs[REG_RSP] = rsp;
  state.rip = entry;
  // No guest frame of this thread is live, so earlier entries are stale.
  state.callret_sp = PushEmptyCallRet(CallRetHome(t));
  t.depth = 1;
  t.left_early = false;
  g_context->ExecuteThread(t.fex);
  if (NoteGuestStop(t, rsp + 8) && !t.left_early && state.callret_sp != CallRetHome(t))
    g_callret_unbalanced.fetch_add(1, std::memory_order_relaxed);
  return state.gregs[REG_RAX];
}

size_t AppendLiteral(char* out, size_t size, size_t used, const char* text) {
  while (*text && used + 1 < size) out[used++] = *text++;
  return used;
}

size_t AppendHex(char* out, size_t size, size_t used, uint64_t value) {
  static constexpr char kHex[] = "0123456789abcdef";
  char tmp[16];
  size_t n = 0;
  do {
    tmp[n++] = kHex[value & 15];
    value >>= 4;
  } while (value);
  used = AppendLiteral(out, size, used, "0x");
  while (n && used + 1 < size) out[used++] = tmp[--n];
  return used;
}

} // namespace

extern "C" {

GuestCpuBackend guest_cpu_backend(void) { return GUEST_CPU_FEX; }
const char* guest_cpu_backend_name(void) { return "FEXCore JIT (ARM64)"; }

int guest_cpu_init(char* error, size_t error_size) {
  std::scoped_lock lock {g_init_mutex};
  if (g_init_state.load() == 0) {
    const long page = sysconf(_SC_PAGESIZE);
    if (page != 4096) {
      std::snprintf(g_init_error, sizeof(g_init_error), "FEXCore needs 4 KiB pages; this kernel uses %ld-byte pages", page);
    } else {
      FEX::Config::InitializeConfigs(FEX::Config::PortableInformation {});
      FEXCore::Config::Initialize();
      FEXCore::Config::AddLayer(FEX::Config::CreateEnvironmentLayer(environ));
      FEXCore::Config::Load();
      FEXCore::Config::Set(FEXCore::Config::CONFIG_IS64BIT_MODE, "1");
      FEXCore::Config::Set(FEXCore::Config::CONFIG_DISABLETELEMETRY, "1");
      // Guest rdtsc reads the bare virtual counter, as the runtime's sceKernelReadTsc must on ARM64.
      FEXCore::Config::Set(FEXCore::Config::CONFIG_SMALLTSCSCALE, "0");
      g_features = FEX::FetchHostFeatures();
      g_context = FEXCore::Context::Context::CreateNewContext(g_features).release();
      void* space = g_context ? mmap(nullptr, kVeneerSpace, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0)
                              : MAP_FAILED;
      if (!g_context) {
        std::snprintf(g_init_error, sizeof(g_init_error), "FEXCore context creation failed");
      } else if (space == MAP_FAILED) {
        std::snprintf(g_init_error, sizeof(g_init_error), "cannot reserve the host-call veneer space (errno %d)", errno);
      } else {
        g_veneer_space = static_cast<uint8_t*>(space);
        g_chunk = g_veneer_space;
        g_veneer_space_used = kChunk;
        if (mprotect(g_chunk, kChunk, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
          std::snprintf(g_init_error, sizeof(g_init_error), "cannot make the veneer page executable (errno %d)", errno);
        } else {
          g_chunk[0] = 0xf4;                      // hlt: the outermost return
          g_chunk[16] = 0x0f; g_chunk[17] = 0x3e; // FEX CALLBACKRET
          __builtin___clear_cache(reinterpret_cast<char*>(g_chunk), reinterpret_cast<char*>(g_chunk + 32));
          g_exit_hlt = reinterpret_cast<uintptr_t>(g_chunk);
          g_callback_return = reinterpret_cast<uintptr_t>(g_chunk + 16);
          g_chunk_used = 32;
          g_syscalls = new Syscalls;
          g_signals = new Signals;
          g_context->SetSignalDelegator(g_signals);
          g_context->SetSyscallHandler(g_syscalls);
          g_context->EnableExitOnHLT();
          if (g_context->InitCore()) {
            g_init_state = 1;
          } else {
            std::snprintf(g_init_error, sizeof(g_init_error), "FEXCore InitCore failed");
          }
        }
      }
    }
    if (g_init_state.load() != 1) g_init_state = -1;
  }
  if (g_init_state.load() == 1) return 0;
  if (error && error_size) std::snprintf(error, error_size, "%s", g_init_error);
  return -1;
}

int guest_cpu_feature(GuestFeature feature) {
  if (g_init_state.load() != 1) return 0;
  switch (feature) {
  case GUEST_FEATURE_AVX:
    return g_features.SupportsAVX ? 1 : 0;
  case GUEST_FEATURE_BMI1:
  case GUEST_FEATURE_LZCNT:
  case GUEST_FEATURE_MOVBE:
  case GUEST_FEATURE_SSE41:
  case GUEST_FEATURE_CONTAINED_FAULTS:
    return 1;
  }
  return 0;
}

uintptr_t guest_host_function(const void* fn, const char* name) {
  if (!fn || g_init_state.load() != 1) return 0;
  std::scoped_lock lock {g_functions_mutex};
  for (const auto& f : g_functions)
    if (f.fn == fn) return f.veneer;
  const uint32_t id = static_cast<uint32_t>(g_functions.size());
  const uintptr_t veneer = AllocateVeneer(id);
  if (!veneer) return 0;
  g_functions.push_back({fn, name, veneer});
  return veneer;
}

uint64_t guest_call_xmm(uintptr_t entry, const uint64_t* args, unsigned count, const uint64_t* xmm, unsigned xmm_count) {
  const CallArgs call {args, count, xmm, xmm_count};
  if (g_halted.load() || g_init_state.load() != 1 || !ValidCall(call) || !EnsureThread()) return 0;
  HostThread& t = t_host;
  auto& state = t.fex->CurrentFrame->State;
  // 4 KiB above the guest rsp: natively such calls have the caller's frames above them.
  if (t.depth == 0) return CallOutermost(entry, call, reinterpret_cast<uint64_t>(t.stack_top) - 4096);
  // Nested: a host function the guest called calls guest code. Keep the interrupted state.
  uint64_t saved_gregs[16];
  std::memcpy(saved_gregs, state.gregs, sizeof(saved_gregs));
  const uint64_t saved_rip = state.rip;
  auto saved_xmm = state.xmm;
  // HandleCallback pushes the empty entry the callee's final ret pops. Restoring also covers a callee that left it
  // unbalanced; only that callee's own entries lie below this point.
  const uint64_t saved_callret_sp = state.callret_sp;
  // Below the caller's frame. ExecuteJITCallback pushes its return address 16 bytes lower, so an rsp 8 past a 16-byte
  // boundary gives the callee the SysV entry alignment (rsp + 8 a multiple of 16).
  const uint64_t rsp = ((state.gregs[REG_RSP] - 256) & ~uint64_t(15)) - 8;
  SetArguments(state, call, rsp - 16);
  state.gregs[REG_RSP] = rsp;
  const uint64_t saved_callback_rsp = t.callback_rsp;
  t.callback_rsp = rsp - 16; // ExecuteJITCallback stores its return address there
  ++t.depth;
  g_context->HandleCallback(t.fex, entry);
  --t.depth;
  t.callback_rsp = saved_callback_rsp;
  const uint64_t result = state.gregs[REG_RAX];
  std::memcpy(state.gregs, saved_gregs, sizeof(saved_gregs));
  state.rip = saved_rip;
  state.xmm = saved_xmm;
  if (state.callret_sp != saved_callret_sp) g_callret_unbalanced.fetch_add(1, std::memory_order_relaxed);
  state.callret_sp = saved_callret_sp;
  return result;
}

uint64_t guest_call(uintptr_t entry, const uint64_t* args, unsigned count) {
  return guest_call_xmm(entry, args, count, nullptr, 0);
}

uint64_t guest_call_on_stack(uintptr_t entry, const uint64_t* args, unsigned count, void* stack_top) {
  const CallArgs call {args, count, nullptr, 0};
  if (g_halted.load() || g_init_state.load() != 1 || !ValidCall(call)) return 0;
  if (t_host.depth) {
    // A second ExecuteThread would replace FEX's ReturningStackLocation for the running outer call.
    std::fprintf(stderr, "Guest CPU (FEX): guest_call_on_stack refused inside a running guest call\n");
    return 0;
  }
  t_host.stack_top = static_cast<uint8_t*>(stack_top);
  if (!EnsureThread()) return 0;
  return CallOutermost(entry, call, reinterpret_cast<uint64_t>(stack_top));
}

void guest_set_gs_base(uint64_t base) {
  t_host.gs_base = base;
  if (t_host.fex) {
    auto& state = t_host.fex->CurrentFrame->State;
    state.gs_cached = state.fs_cached = base;
  }
}

void guest_set_stack(void* stack_top) { t_host.stack_top = static_cast<uint8_t*>(stack_top); }

void guest_cpu_thread_exit(void) {
  HostThread& t = t_host;
  if (t.depth) return;
  if (t.fex) {
    g_context->DestroyThread(t.fex);
    g_contexts_destroyed.fetch_add(1, std::memory_order_relaxed);
  }
  UnmapCallRetStack(t.callret);
  if (t.own_stack) munmap(t.own_stack, kTempStack);
  delete t.segments;
  t = HostThread {};
}

void guest_cpu_call_info(uint64_t* stack_low, uint64_t* stack_high, uint64_t* return_address) {
  const HostThread& t = t_host;
  *stack_high = reinterpret_cast<uint64_t>(t.stack_top);
  *stack_low = t.own_stack ? reinterpret_cast<uint64_t>(t.own_stack) : 0;
  *return_address = g_exit_hlt;
}

void guest_cpu_invalidate_code(uint64_t address, uint64_t size) {
  if (g_init_state.load() != 1 || !size) return;
  // Both calls require the caller to hold the invalidation mutex exclusively (as FEX's own frontends do). Their
  // lock check is a try_lock even in release builds: called without the mutex, it takes it and never releases it,
  // and every later block compile then waits forever on the shared lock.
  auto lock = FEXCore::GuardSignalDeferringSectionWithFallback(g_context->GetCodeInvalidationMutex(), nullptr);
  g_context->InvalidateCodeBuffersCodeRange(address, size);
  if (t_host.fex) g_context->InvalidateThreadCachedCodeRange(t_host.fex, address, size);
}

int guest_cpu_signal(int sig, void* info_, void* context_) {
  auto* info = static_cast<siginfo_t*>(info_);
  auto* context = static_cast<ucontext_t*>(context_);
  HostThread& t = t_host;
  if (!info || !context || !t.fex) return 0;
  const auto pc = static_cast<uintptr_t>(context->uc_mcontext.pc);
  // Re-centring loses only predictions; every pop is still checked against the real return address.
  if (sig == SIGSEGV && InCallRetGuard(t, reinterpret_cast<uintptr_t>(info->si_addr)) &&
      g_context->IsAddressInCodeBuffer(t.fex, pc) && IsCallRetAccess(*reinterpret_cast<const uint32_t*>(pc))) {
    context->uc_mcontext.regs[kCallRetSpRegister] = CallRetHome(t);
    g_callret_recentred.fetch_add(1, std::memory_order_relaxed);
    return 1;
  }
  // Misaligned guest atomics in translated code raise SIGBUS with BUS_ADRALN; FEX fixes them up.
  if (sig != SIGBUS || info->si_code != BUS_ADRALN) return 0;
  if (!g_context->IsAddressInCodeBuffer(t.fex, pc)) return 0;
  auto* registers = reinterpret_cast<uint64_t*>(context->uc_mcontext.regs);
  const auto adjustment = FEXCore::ArchHelpers::Arm64::HandleUnalignedAccess(
    t.fex, FEXCore::ArchHelpers::Arm64::UnalignedHandlerType::HalfBarrier, pc, registers);
  if (!adjustment) return 0;
  context->uc_mcontext.pc = pc + *adjustment;
  return 1;
}

int guest_context_get(GuestContext* out) {
  HostThread& t = t_host;
  if (!t.hle_frame) return 0;
  const auto& st = t.hle_frame->State;
  std::memcpy(out->gpr, st.gregs, sizeof(out->gpr));
  {
    std::scoped_lock lock {g_functions_mutex};
    out->rip = g_functions[t.hle_id].veneer + kVeneerRetOffset; // resumes at the veneer's ret
  }
  out->mxcsr = st.mxcsr;
  out->fcw = st.FCW;
  return 1;
}

int guest_context_set(const GuestContext* in) {
  HostThread& t = t_host;
  if (!t.hle_frame) return 0;
  auto& st = t.hle_frame->State;
  std::memcpy(st.gregs, in->gpr, sizeof(in->gpr));
  // The JIT continues with the veneer's ret: a state that resumes elsewhere gets its rip pushed for that ret.
  const uint64_t r = in->rip;
  const auto begin = reinterpret_cast<uint64_t>(g_veneer_space);
  const bool veneer_ret = r >= begin && r < begin + kVeneerSpace && (r & (kVeneerSize - 1)) == kVeneerRetOffset;
  if (!veneer_ret) {
    st.gregs[REG_RSP] -= 8;
    std::memcpy(reinterpret_cast<void*>(st.gregs[REG_RSP]), &in->rip, 8);
  }
  st.mxcsr = in->mxcsr;
  st.FCW = in->fcw;
  t.hle_replaced = true;
  return 1;
}

int guest_cpu_return_now(uint64_t retval) {
  HostThread& t = t_host;
  if (!t.hle_frame || !t.outer_exit_rsp) return 0;
  auto& st = t.hle_frame->State;
  if (g_halted.load()) {
    if (!LeaveGuestLevel(t, st, retval)) return 0;
  } else {
    // Thread exit abandons nested levels on purpose.
    t.left_early = true;
    st.gregs[REG_RAX] = retval;
    st.gregs[REG_RSP] = t.outer_exit_rsp - 8;
    std::memcpy(reinterpret_cast<void*>(st.gregs[REG_RSP]), &g_exit_hlt, 8);
  }
  t.hle_replaced = true;
  return 1;
}

void guest_cpu_stats(GuestCpuStats* out) {
  out->contexts_created = g_contexts_created.load(std::memory_order_relaxed);
  out->contexts_destroyed = g_contexts_destroyed.load(std::memory_order_relaxed);
  out->callret_unbalanced = g_callret_unbalanced.load(std::memory_order_relaxed);
  out->callret_recentred = g_callret_recentred.load(std::memory_order_relaxed);
}

void guest_cpu_halt(void) { g_halted.store(true, std::memory_order_release); }
int guest_cpu_halted(void) { return g_halted.load(std::memory_order_acquire) ? 1 : 0; }
void guest_cpu_halt_reset(void) { g_halted.store(false, std::memory_order_release); }

int guest_cpu_take_fault_context(GuestFault* out, GuestContext* ctx) {
  HostThread& t = t_host;
  if (!t.has_fault) return 0;
  if (out) *out = t.fault;
  if (ctx) *ctx = t.fault_ctx;
  t.has_fault = false;
  return 1;
}

int guest_cpu_take_fault(GuestFault* out) { return guest_cpu_take_fault_context(out, nullptr); }

size_t guest_cpu_signal_describe(int sig, void* info_, void* context_, char* out, size_t size) {
  (void)sig;
  (void)info_;
  if (!out || size < 2 || g_init_state.load() != 1 || !g_context || !context_) return 0;
  HostThread& t = t_host;
  if (!t.fex || !t.depth) return 0;
  auto* context = static_cast<ucontext_t*>(context_);
  const auto host_pc = static_cast<uintptr_t>(context->uc_mcontext.pc);
  if (!g_context->IsAddressInCodeBuffer(t.fex, host_pc)) return 0;
  const uint64_t guest_rip = g_context->RestoreRIPFromHostPC(t.fex, host_pc);
  const auto& st = t.fex->CurrentFrame->State;
  size_t n = 0;
  n = AppendLiteral(out, size, n, "FEX guest fault: rip ");
  n = AppendHex(out, size, n, guest_rip);
  n = AppendLiteral(out, size, n, " rsp ");
  n = AppendHex(out, size, n, st.gregs[REG_RSP]);
  n = AppendLiteral(out, size, n, " rbp ");
  n = AppendHex(out, size, n, st.gregs[FEXCore::X86State::REG_RBP]);
  n = AppendLiteral(out, size, n, " rax ");
  n = AppendHex(out, size, n, st.gregs[REG_RAX]);
  n = AppendLiteral(out, size, n, " rdi ");
  n = AppendHex(out, size, n, st.gregs[REG_RDI]);
  n = AppendLiteral(out, size, n, "\n");
  out[n] = 0;
  return n;
}

} // extern "C"
