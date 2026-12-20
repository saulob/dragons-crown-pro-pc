/* Native x86-64 loader: maps the prepared PS4 image and runs the original code on the host CPU. */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <inttypes.h>
#include "dcp_sdl_compat.h"
#include "boot_tables.h"
#include "dcp_build_id.h"
#include "dcp_video_backend.h"
#include "runtime.h"
#include "trophies/trophy_runtime.h"
#include "runtime_cheats.h"
#include "runtime_integrity.h"
#include "runtime_online.h"
#include "menu_buttons.h"
#include "skip_intro.h"
#include "default_message_hook.h"
#include "gallery_unlock.h"
#include "item_attack_cap.h"
#include "appearance_hooks.h"
#include "appearance_session.h"
#include "hp_override_hooks.h"
#include "endgame_unlocks.h"
#include "character_highlight.h"
#include "kraken_fix.h"
#include "party_pass_guard.h"
#include "touch_absolute.h"
#include "native_frames.h"
#include "skip_offers.h"
#include "startup_save_hook.h"
#include "exit_game_hook.h"
#include "early_story_online.h"
#include "boss_battle.h"
#include "boss_battle_online.h"
#include "boss_battle_text.h"
#include "boss_battle_record.h"
#include "ai_cooking.h"
#include "cooking_timer.h"
#include "boss_battle_telemetry.h"
#include "combat_hooks.h"
#include "cyrillic_glyphs.h"
#include "hangul_glyphs.h"
#include "latin_glyphs.h"
#include "system_type_hook.h"
#include "party_hook.h"
#include "comms_bridge.h"
#include "comms_text.h"
#include "comms_session.h"
#include "pass_points.h"
#include "ultrawide_hooks.h"
#include "advanced_camera.h"
#include "voice_hooks.h"
#include "dcpgpu.h"
#include "dcp_launcher.h"
#include "headless.h"
#include "startup_phase.h"
#include "headless_boot.h"
#include "cxx_exception_type.h"
#include "fault_origin.h"
#include "dcp_resolution.h"
#include "feature_sites.h"
#include "runtime_log.h"
#include "isa_emulate.h"
#include "simulate_crash.h"
#include "lzcnt_compat.h"
#include "discord_presence.h"
#if !defined(__x86_64__) || !defined(__GNUC__)
#error Dragon's Crown Pro PC requires x86-64 GCC or Clang (including MinGW).
#endif
#ifdef _WIN32
#include <windows.h>
#include "crash_dump.h"
#include "module_diagnostics.h"
#else
#include <sys/mman.h>
#include <malloc.h>
#include <unistd.h>
#include <signal.h>
#include <ucontext.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#endif

typedef BootSegment Segment;
typedef BootReloc Reloc;
static char (*names)[128];
static uint64_t import_count;
static unsigned char *image;
static const DcpResolution *render_resolution=&dcp_resolutions[0];
static const DcpAspectRatio *aspect_ratio=&dcp_aspect_ratios[0];
static DcpResolution render_target;
static size_t page_size;
typedef BootModule LinkedModule;
static LinkedModule modules[BOOT_TABLES_MAX_MODULES];
static uint64_t module_count;
static int entered_game;
static int gpu_enabled;

static uint64_t native_frames_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000000ull+(uint64_t)t.tv_nsec;
}

static void native_frames_sleep(uint64_t ns) {
#ifdef _WIN32
    compat_sleep_ns(ns);
#else
    struct timespec t={(time_t)(ns/1000000000ull),(long)(ns%1000000000ull)};
    nanosleep(&t,NULL);
#endif
}

static void fail(const char *message) { fprintf(stderr, "ERROR: %s\n", message); exit(1); }

/* A cheat changed gameplay: the boss fight and the combat interval in progress can no longer rank. */
static void cheat_used(void) {
    boss_battle_telemetry_cheat_used();
    combat_statistics_cheat_used();
}
/* Who gained: those characters or the shared resources of the campaign save (never its isolated copy) are marked. */
static void cheat_benefit(int benefit, uint64_t unit_or_owner) {
    runtime_integrity_cheat_benefit(benefit, unit_or_owner);
    combat_statistics_integrity_changed();
}
/* For failures after the GPU threads started: exit() would run destructors under them. */
static void fail_running(const char *message) { fprintf(stderr, "ERROR: %s\n", message); runtime_log_flush(); _exit(1); }
static size_t round_page(size_t size) { return (size + page_size - 1) & ~(page_size - 1); }
static void *allocate(size_t size) {
    void *low=runtime_low_map(size,PROT_READ|PROT_WRITE);
    if (low) return low;
#ifdef _WIN32
    void *p = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) fail("VirtualAlloc failed");
#else
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) fail("mmap failed");
#endif
    return p;
}
static void protect(void *p, size_t size, unsigned flags) {
#ifdef _WIN32
    DWORD old, mode = PAGE_NOACCESS;
    if (flags & 1) mode = (flags & 2) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    else if (flags & 2) mode = PAGE_READWRITE;
    else if (flags & 4) mode = PAGE_READONLY;
    if (!VirtualProtect(p, size, mode, &old)) fail("VirtualProtect failed");
    FlushInstructionCache(GetCurrentProcess(), p, size);
#else
    int mode = ((flags & 4) ? PROT_READ : 0) | ((flags & 2) ? PROT_WRITE : 0) | ((flags & 1) ? PROT_EXEC : 0);
    if (mprotect(p, size, mode)) fail("mprotect failed");
#endif
}
static ABI __attribute__((noreturn)) void unresolved(uint32_t id, uintptr_t argument) {
    if (id >= import_count) fail("bad import trap index");
    printf("STOP: first unsupported PS4 import: %s (index %u)\n", names[id], id);
    printf("API: %s\n", runtime_import_name(names[id]));
    printf("Caller return offset: 0x%" PRIxPTR "; first argument: 0x%" PRIxPTR "\n",
           (uintptr_t)__builtin_return_address(0) - (uintptr_t)image, argument);
    uintptr_t caller=(uintptr_t)__builtin_return_address(0)-(uintptr_t)image;
    for (uint64_t m=0;m<module_count;++m)
        if (caller>=modules[m].base && caller-modules[m].base<modules[m].size)
            printf("Caller in linked module %" PRIu64 " (%s): +0x%" PRIxPTR "\n",m,m==0 ? "libc.prx" : "system module",caller-modules[m].base);
    runtime_report();
    puts(entered_game ? "Original guest entry instructions executed; game initialization is incomplete." :
                        "Native libc initialization is incomplete; game entry has not run.");
    runtime_log_flush();
    _exit(20); /* no destructors: GPU, audio and guest threads are still running */
}
#ifndef _WIN32
/* enter_on_stack(entry, arg0, arg1, stack_top): call entry(arg0,arg1) on a new stack. */
void enter_on_stack(void *entry, void *arg0, void *arg1, void *top);
__asm__(".text\n.globl enter_on_stack\nenter_on_stack:\n"
        " push %rbp\n mov %rsp,%rbp\n and $-16,%rcx\n mov %rcx,%rsp\n"
        " mov %rdi,%rax\n mov %rsi,%rdi\n mov %rdx,%rsi\n call *%rax\n"
        " mov %rbp,%rsp\n pop %rbp\n ret\n");
#endif
static ABI void guest_exit(void) { puts("Runtime: process finalizer callback reached"); }
static void log_cpu(void) {
    char name[64], sets[96], native[32], machine[96];
    const IsaHostFeatures host=isa_host_features();
    isa_host_name(name,sizeof(name));
    printf("CPU: %s\n",name);
    isa_native_machine(native,sizeof(native));
    isa_format_host_machine(native,machine,sizeof(machine));
    printf("Host: %s\n",machine);
    if (isa_missing_sets(host,1,sets,sizeof(sets))) printf("CPU: emulating %s\n",sets);
    if (isa_missing_sets(host,0,sets,sizeof(sets))) printf("CPU: missing %s, which cannot be emulated\n",sets);
}
/* A DcpGraphicsCheck for the processor, which runs the game's PS4 (Jaguar) code directly. */
static int cpu_usable(char *cause, size_t cause_size, char *advice, size_t advice_size) {
    char missing[96];
    if (!isa_missing_sets(isa_host_features(),0,missing,sizeof(missing))) return 1;
    snprintf(cause,cause_size,"This processor lacks %s, which the game's PS4 code needs.",missing);
    snprintf(advice,advice_size,"The game needs an Intel Core 2nd generation (Sandy Bridge), AMD FX or newer processor.");
    return 0;
}
#ifndef _WIN32
static const char *renderer_settings_file;
static int system_usable(char *cause, size_t cause_size, char *advice, size_t advice_size) {
    return cpu_usable(cause,cause_size,advice,advice_size) && dcp_check_renderer(renderer_settings_file,cause,cause_size,advice,advice_size);
}
#endif
#ifdef _WIN32
static int annotate_address(char *out, size_t size, uintptr_t address) {
    if (image && address-(uintptr_t)image<0x20000000) { snprintf(out,size,"guest offset 0x%" PRIxPTR,address-(uintptr_t)image); return 1; }
    return module_diagnostics_describe(out,size,address);
}
static void describe_address(char *out, size_t size, uintptr_t address) {
    if (!annotate_address(out,size,address)) snprintf(out,size,"%p",(void *)address);
}
static int read_own_memory(uintptr_t address, void *out, size_t size) {
    SIZE_T got=0;
    return ReadProcessMemory(GetCurrentProcess(),(const void *)address,out,size,&got) && got==size;
}
/* Only the unhandled filter gets here with a C++ exception: the vectored handler lets every throw reach its catch. */
static void report_uncaught_cxx(const EXCEPTION_RECORD *record) {
    char type[128];
    if (record->NumberParameters>=1 && dcp_cxx_exception_type((uintptr_t)record->ExceptionInformation[0],read_own_memory,type,sizeof(type)))
        fprintf(stderr,"Crash: uncaught C++ exception of type %s\n",type);
    else
        fprintf(stderr,"Crash: uncaught C++ exception, type unreadable\n");
}
static int fatal_reported;
static DWORD fatal_thread;
static EXCEPTION_POINTERS *fatal_info;
static char fatal_line[768];
static LONG fatal_exception(EXCEPTION_POINTERS *info) {
    if (__atomic_exchange_n(&fatal_reported,1,__ATOMIC_ACQ_REL)) {
        /* A fault inside the report itself ends the process instead of waiting for itself; the dump is still the first fault's. */
        if (__atomic_load_n(&fatal_thread,__ATOMIC_ACQUIRE)==GetCurrentThreadId()) {
            if (fatal_line[0]) runtime_log_write_direct(fatal_line);
            dcp_crash_dump_write(fatal_info,fatal_thread);
            TerminateProcess(GetCurrentProcess(),3);
        }
        Sleep(INFINITE);
    }
    fatal_info=info;
    __atomic_store_n(&fatal_thread,GetCurrentThreadId(),__ATOMIC_RELEASE);
    runtime_log_mark_crash();
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    const CONTEXT *c=info->ContextRecord;
    char where[MAX_PATH+64];
    describe_address(where,sizeof(where),(uintptr_t)c->Rip);
    snprintf(fatal_line,sizeof(fatal_line),"FATAL exception 0x%08lx at %p (%s) thread %lu\n",
             record->ExceptionCode,(void *)c->Rip,where,GetCurrentThreadId());
    if (record->ExceptionCode==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2)
        fprintf(stderr,"Fault: %s access to %p at %s (thread %lu)\n",
                record->ExceptionInformation[0]==1 ? "write" : record->ExceptionInformation[0]==8 ? "execute" : "read",
                (void *)record->ExceptionInformation[1],where,GetCurrentThreadId());
    else
        fprintf(stderr,"Fault: exception 0x%08lx at %s (thread %lu)\n",record->ExceptionCode,where,GetCurrentThreadId());
    if (record->ExceptionCode==DCP_CXX_EXCEPTION_CODE) report_uncaught_cxx(record);
    module_diagnostics_report_crash((uintptr_t)c->Rip,
        record->ExceptionCode==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2 ? (uintptr_t)record->ExceptionInformation[1] : (uintptr_t)c->Rip,
        (uintptr_t)image,0x20000000);
    module_diagnostics_report_backtrace(c,(uintptr_t)image,0x20000000);
    fprintf(stderr,"  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n",
            c->Rax,c->Rbx,c->Rcx,c->Rdx,c->Rsi,c->Rdi,c->Rbp,c->Rsp);
    fprintf(stderr,"  r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx\n  r12=%016llx r13=%016llx r14=%016llx r15=%016llx\n",
            c->R8,c->R9,c->R10,c->R11,c->R12,c->R13,c->R14,c->R15);
    char game_context[192];
    if (runtime_kraken_crash_context(game_context,sizeof(game_context))) fprintf(stderr,"Crash context: %s\n",game_context);
    if (gpu_enabled) dcpgpu_dump_guest_writes(info);
    /* Top stack words: after a call through a null pointer [rsp] is the caller's return address. */
    uintptr_t words[8];
    SIZE_T read=0;
    if (ReadProcessMemory(GetCurrentProcess(),(void *)c->Rsp,words,sizeof(words),&read) && read==sizeof(words))
        for (int i=0;i<8;++i) {
            if (annotate_address(where,sizeof(where),words[i])) fprintf(stderr,"  [rsp+%02x] %016llx %s\n",i*8,(unsigned long long)words[i],where);
            else fprintf(stderr,"  [rsp+%02x] %016llx\n",i*8,(unsigned long long)words[i]);
        }
    /* rbp chain (guest and host code keep frame pointers). */
    uintptr_t rbp=(uintptr_t)c->Rbp;
    for (int depth=0; depth<24 && rbp; ++depth) {
        uintptr_t frame[2];
        SIZE_T got=0;
        if (!ReadProcessMemory(GetCurrentProcess(),(void *)rbp,frame,sizeof(frame),&got) || got!=sizeof(frame) || frame[0]<=rbp) break;
        describe_address(where,sizeof(where),frame[1]);
        fprintf(stderr,"  #%d %s\n",depth,where);
        rbp=frame[0];
    }
    runtime_log_flush();
    runtime_log_write_direct(fatal_line);
    dcp_crash_dump_write(info,fatal_thread);
    TerminateProcess(GetCurrentProcess(),3);
    return EXCEPTION_CONTINUE_SEARCH;
}
static FaultAddress classify_fault_address(uintptr_t address, HMODULE self) {
    HMODULE module=NULL;
    if (image && address-(uintptr_t)image<0x20000000) return FAULT_ADDRESS_GUEST;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCSTR)address,&module) || !module)
        return FAULT_ADDRESS_UNLISTED;
    return module==self ? FAULT_ADDRESS_SELF : FAULT_ADDRESS_OTHER_MODULE;
}
static FaultAddress classify_caller(const CONTEXT *c, HMODULE self) {
    uintptr_t caller=0;
    SIZE_T got=0;
    if (!ReadProcessMemory(GetCurrentProcess(),(void *)c->Rsp,&caller,sizeof(caller),&got) || got!=sizeof(caller)) return FAULT_ADDRESS_UNLISTED;
    return classify_fault_address(caller,self);
}
static LONG CALLBACK vectored_fault(EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD *record=info->ExceptionRecord;
    DWORD code=record->ExceptionCode;
    if (code==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2) {
        /* GPU page tracking (write-protected guest pages) is resolved first. */
        if (gpu_enabled && dcpgpu_handle_fault(info,(void *)record->ExceptionInformation[1])) return EXCEPTION_CONTINUE_EXECUTION;
        if (runtime_fault_recover) {
            /* A speculative guest memory read (GPU draw preparation) faulted: the thread resumes
             * in dcp_longjmp, outside the exception dispatcher, back at its recovery point. */
            unsigned long long *buffer=*runtime_fault_recover;
            runtime_fault_recover=NULL;
            CONTEXT *c=info->ContextRecord;
            c->Rsp=((c->Rsp-128)&~(DWORD64)15)-40;
            c->Rcx=(DWORD64)(uintptr_t)buffer;
            c->Rdx=1;
            c->Rip=(DWORD64)(uintptr_t)dcp_longjmp;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code==EXCEPTION_ILLEGAL_INSTRUCTION && image && (uintptr_t)info->ContextRecord->Rip-(uintptr_t)image<0x20000000) {
        /* Jaguar's MOVBE and BMI1 trap on hosts without them; LZCNT does not, so it is rewritten at load. */
        CONTEXT *c=info->ContextRecord;
        _Static_assert(offsetof(CONTEXT,R15)-offsetof(CONTEXT,Rax)==15*sizeof(DWORD64),"CONTEXT register order");
        uint64_t flags=c->EFlags;
        size_t length=isa_emulate((const uint8_t *)(uintptr_t)c->Rip,c->Rip,&c->Rax,&flags);
        if (length) {
            c->EFlags=(DWORD)flags;
            c->Rip+=length;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code==EXCEPTION_ACCESS_VIOLATION || code==EXCEPTION_ILLEGAL_INSTRUCTION || code==EXCEPTION_PRIV_INSTRUCTION ||
        code==EXCEPTION_STACK_OVERFLOW || code==EXCEPTION_INT_DIVIDE_BY_ZERO || code==EXCEPTION_DATATYPE_MISALIGNMENT) {
        /* Faults in guest code, the loader or the runtime end the process with a report; drivers
         * and system libraries may handle their own exceptions. */
        HMODULE self=GetModuleHandleA(NULL);
        const FaultAddress at=classify_fault_address((uintptr_t)info->ContextRecord->Rip,self);
        if (fault_is_ours(at,at==FAULT_ADDRESS_UNLISTED ? classify_caller(info->ContextRecord,self) : at))
            return fatal_exception(info);
    }
    /* DCP_STRICT_HANDLES=1: a closed or invalid handle used anywhere is reported (diagnostics). */
    if (code==0xC0000008 /* STATUS_INVALID_HANDLE */) return fatal_exception(info);
    return EXCEPTION_CONTINUE_SEARCH;
}
static LONG WINAPI unhandled_fault(EXCEPTION_POINTERS *info) { return fatal_exception(info); }
/* runtime_log_fatal's reporter: a GPU assertion raises no exception, so it gets its own crash report and minidump. */
static void report_fatal_stop(const char *what, int status) {
    (void)status;
    if (__atomic_exchange_n(&fatal_reported,1,__ATOMIC_ACQ_REL)) {
        /* A fault report owns the process end; it finishes within its bounded dump wait. */
        Sleep(90000);
        return;
    }
    __atomic_store_n(&fatal_thread,GetCurrentThreadId(),__ATOMIC_RELEASE);
    runtime_log_flush();
    dcp_crash_dump_fatal_stop(what);
}
/* Guest code reads its TCB with `mov rax, gs:[0]` (the boot image builder rewrote fs:[0]); on Windows
 * the displacement becomes the TEB TLS slot that holds the guest TCB (runtime_thread.c). */
uint32_t runtime_thread_tcb_offset(void);
static uint64_t patch_tcb_loads(const Segment *segments, uint64_t count) {
    static const unsigned char load[]={0x65,0x48,0x8b,0x04,0x25,0,0,0,0};
    uint32_t displacement=runtime_thread_tcb_offset();
    uint64_t patched=0;
    for (uint64_t s=0;s<count;++s) {
        if (!(segments[s].flags&1) || segments[s].size<sizeof(load)) continue;
        unsigned char *at=image+segments[s].address, *end=at+segments[s].size-sizeof(load);
        for (; at<=end; ++at)
            if (at[0]==0x65 && !memcmp(at,load,sizeof(load))) { memcpy(at+5,&displacement,4); ++patched; at+=sizeof(load)-1; }
    }
    return patched;
}
#endif
#ifndef _WIN32
static void fault(int sig, siginfo_t *info, void *context) {
    /* GPU page tracking (write-protected guest pages) is resolved first. */
    if (gpu_enabled && sig == SIGSEGV && dcpgpu_handle_fault(context, info->si_addr)) return;
    /* A speculative guest memory read (runtime_memory.c) failed: resume its recovery point. */
    if ((sig == SIGSEGV || sig == SIGBUS) && runtime_fault_recover) {
        sigjmp_buf *recover = runtime_fault_recover;
        runtime_fault_recover = NULL;
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, sig);
        pthread_sigmask(SIG_UNBLOCK, &unblock, NULL);
        siglongjmp(*recover, 1);
    }
    if (sig == SIGILL) {
        static const int order[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
                                      REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
        ucontext_t *state = context;
        uint64_t gpr[16];
        for (int i = 0; i < 16; ++i) gpr[i] = (uint64_t)state->uc_mcontext.gregs[order[i]];
        uint64_t at = (uint64_t)state->uc_mcontext.gregs[REG_RIP], flags = (uint64_t)state->uc_mcontext.gregs[REG_EFL];
        size_t length = at - (uintptr_t)image < 0x20000000 ? isa_emulate((const uint8_t *)(uintptr_t)at, at, gpr, &flags) : 0;
        if (length) {
            for (int i = 0; i < 16; ++i) state->uc_mcontext.gregs[order[i]] = (greg_t)gpr[i];
            state->uc_mcontext.gregs[REG_EFL] = (greg_t)flags;
            state->uc_mcontext.gregs[REG_RIP] = (greg_t)(at + length);
            return;
        }
    }
    runtime_log_mark_crash();
    /* The process is terminating: dladdr/snprintf are acceptable here. */
    ucontext_t *uc = context;
    uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    char line[512];
    Dl_info where;
    snprintf(line, sizeof(line), "Crash: startup phase: %s\n", dcp_startup_phase_current());
    { ssize_t written_=write(2, line, strlen(line)); (void)written_; }
    if (rip - (uintptr_t)image < 0x10000000)
        snprintf(line, sizeof(line), "Guest fault (signal %d) at guest offset 0x%lx, address %p\n",
                 sig, (unsigned long)(rip - (uintptr_t)image), info->si_addr);
    else if (dladdr((void *)rip, &where) && where.dli_fname)
        snprintf(line, sizeof(line), "Host fault (signal %d) in %s+0x%lx (%s), address %p\n", sig, where.dli_fname,
                 (unsigned long)(rip - (uintptr_t)where.dli_fbase), where.dli_sname ? where.dli_sname : "?", info->si_addr);
    else
        snprintf(line, sizeof(line), "Fault (signal %d) at RIP %p, address %p\n", sig, (void *)rip, info->si_addr);
    { ssize_t written_=write(2, line, strlen(line)); (void)written_; }
    char game_context[192];
    if (runtime_kraken_crash_context(game_context, sizeof(game_context))) {
        snprintf(line, sizeof(line), "Crash context: %s\n", game_context);
        ssize_t written_=write(2, line, strlen(line)); (void)written_;
    }
    if (gpu_enabled) dcpgpu_dump_guest_writes(context);
    /* Host call chain (frames with unwind info; guest frames end it). */
    void *frames[32];
    int depth = backtrace(frames, 32);
    for (int i = 2; i < depth; ++i) {
        if (dladdr(frames[i], &where) && where.dli_fname)
            snprintf(line, sizeof(line), "  #%d %s+0x%lx (%s)\n", i, where.dli_fname,
                     (unsigned long)((uintptr_t)frames[i] - (uintptr_t)where.dli_fbase), where.dli_sname ? where.dli_sname : "?");
        else
            snprintf(line, sizeof(line), "  #%d %p\n", i, frames[i]);
        ssize_t written_=write(2, line, strlen(line)); (void)written_;
    }
    runtime_log_flush();
    _exit(128 + sig);
}
#endif
#ifndef _WIN32
/* Watchdog: dump RIP and the rbp frame chain of every thread (guest offsets
 * when inside the image). Reads use process_vm_readv so bad frames cannot fault. */
static uintptr_t exe_base;
static void write_hex(char *out, uint64_t v) {
    const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) out[i] = digits[(v >> (60 - i * 4)) & 15];
}
static void dump_frames(ucontext_t *uc) {
    char line[] = "  tid=0000000000000000 rip=0000000000000000 image-relative=0000000000000000 host-relative=0000000000000000\n";
    uintptr_t rip=(uintptr_t)uc->uc_mcontext.gregs[REG_RIP], rbp=(uintptr_t)uc->uc_mcontext.gregs[REG_RBP];
    uint64_t tid=(uint64_t)gettid();
    /* First argument register: the lock address when a thread waits on a futex. */
    char arg[]="  tid=0000000000000000 rdi=0000000000000000\n";
    write_hex(arg+6,tid); write_hex(arg+27,(uint64_t)uc->uc_mcontext.gregs[REG_RDI]);
    { ssize_t written_=write(2,arg,sizeof(arg)-1); (void)written_; }
    for (int depth=0; depth<24; ++depth) {
        write_hex(line+6,tid); write_hex(line+27,rip); write_hex(line+59,rip-(uintptr_t)image); write_hex(line+90,rip-exe_base);
        { ssize_t written_=write(2,line,sizeof(line)-1); (void)written_; }
        uintptr_t frame[2];
        struct iovec local={frame,sizeof(frame)}, remote={(void *)rbp,sizeof(frame)};
        if (!rbp || process_vm_readv(getpid(),&local,1,&remote,1,0)!=(ssize_t)sizeof(frame)) break;
        if (frame[0]<=rbp) break;
        rbp=frame[0]; rip=frame[1];
    }
}
static void thread_dump(int sig, siginfo_t *info, void *context) { (void)sig; (void)info; dump_frames(context); }
static void watchdog(int sig, siginfo_t *info, void *context) {
    (void)info;
    runtime_log_mark_crash();
    const char head[]="STOP: watchdog timeout; thread stacks:\n";
    { ssize_t written_=write(2,head,sizeof(head)-1); (void)written_; }
    dump_frames(context);
    int dir=open("/proc/self/task",O_RDONLY|O_DIRECTORY);
    char buffer[4096];
    long n;
    pid_t self=gettid();
    while (dir>=0 && (n=syscall(SYS_getdents64,dir,buffer,sizeof(buffer)))>0)
        for (long at=0; at<n;) {
            struct { uint64_t ino; int64_t off; unsigned short reclen; unsigned char type; char name[]; } *d=(void *)(buffer+at);
            pid_t tid=(pid_t)strtol(d->name,NULL,10);
            if (tid>0 && tid!=self) { syscall(SYS_tgkill,getpid(),tid,SIGUSR2); usleep(20000); }
            at+=d->reclen;
        }
    usleep(100000);
    runtime_log_flush();
    _exit(128 + sig);
}
#endif
/* param.sfo lookup: string or integer value of key, 0 when absent. */
static int sfo_value(const char *path, const char *key, char *text, size_t text_size, uint32_t *number) {
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    unsigned char data[65536];
    size_t n=fread(data,1,sizeof(data),f); fclose(f);
    if (n<20 || memcmp(data,"\0PSF",4)) return 0;
    uint32_t keys, values, count;
    memcpy(&keys,data+8,4); memcpy(&values,data+12,4); memcpy(&count,data+16,4);
    for (uint32_t i=0;i<count && 20+i*16+16<=n;++i) {
        const unsigned char *e=data+20+i*16;
        uint16_t key_offset, format; uint32_t length, offset;
        memcpy(&key_offset,e,2); memcpy(&format,e+2,2); memcpy(&length,e+4,4); memcpy(&offset,e+12,4);
        if (keys+key_offset>=n || values+offset+length>n || strcmp((const char *)data+keys+key_offset,key)) continue;
        if (format==0x0404 && number && length>=4) { memcpy(number,data+values+offset,4); return 1; }
        if (text && text_size) {
            size_t copy=length<text_size-1 ? length : text_size-1;
            memcpy(text,data+values+offset,copy); text[copy]=0;
        }
        return 1;
    }
    return 0;
}
static int mapped(Segment *segments, uint64_t count, uint64_t address, uint64_t bytes) {
    return boot_tables_mapped(segments, count, address, bytes);
}
/* Widens the scene pass projections when every condition holds, then installs the guest hooks; logs one line either
 * way and returns 1 when it applied. A site that does not match leaves the image as it was. */
static int install_true_ultrawide(int requested, const DcpGameBuild *build, const DcpFeatureSites *located, uint64_t image_size,
                                   uint64_t entry, size_t slot_offset, uint8_t *stubs) {
    const double scale=dcp_true_ultrawide_scale(aspect_ratio,&render_target);
    char detail[720];
    int effective=0;
    if (!requested) snprintf(detail,sizeof(detail),"off in the settings");
    else if (!dcp_true_ultrawide_applies(aspect_ratio)) snprintf(detail,sizeof(detail),"the aspect ratio is not wider than 16:9");
    else if (!build || !build->true_ultrawide) snprintf(detail,sizeof(detail),"pass projection not verified for this game build");
    else if (build->features_by_signature) {
        DcpOrthoSite loads[DCP_ORTHO_LOADS];
        for (int i=0;i<DCP_ORTHO_LOADS;++i) { loads[i].offset=located->ultrawide_sites.ortho_loads[i]; loads[i].value=dcp_pass_ortho_sites[i].value; }
        char hooks[400], loads_error[300];
        if (!located->ultrawide) snprintf(detail,sizeof(detail),"%s",located->ultrawide_failure);
        else if (!ultrawide_hooks_install_located(image,image_size,entry,&located->ultrawide_sites,stubs,
                                                  ultrawide_hooks_stub_bytes(),scale,hooks,sizeof(hooks)))
            snprintf(detail,sizeof(detail),"hooks not installed (%s)",hooks);
        else if (!dcp_apply_true_ultrawide(image,image_size,slot_offset,loads,DCP_ORTHO_LOADS,scale,loads_error,sizeof(loads_error)))
            snprintf(detail,sizeof(detail),"projection loads not applied (%s)",loads_error);
        else {
            effective=1;
            snprintf(detail,sizeof(detail),"%d/%d sites found by signature, horizontal x%.4f, vertical unchanged",
                     DCP_ULTRAWIDE_SITE_COUNT,DCP_ULTRAWIDE_SITE_COUNT,scale);
        }
    }
    else if (dcp_apply_true_ultrawide(image,image_size,slot_offset,dcp_pass_ortho_sites,DCP_PASS_ORTHO_SITE_COUNT,scale,
                                      detail,sizeof(detail))) {
        char hooks[400];
        ultrawide_hooks_install(image,image_size,entry,stubs,ultrawide_hooks_stub_bytes(),scale,hooks,sizeof(hooks));
        effective=1;
        snprintf(detail,sizeof(detail),"pass projection %d sites, horizontal x%.4f, vertical unchanged; %s",
                 DCP_PASS_ORTHO_SITE_COUNT,scale,hooks);
    }
    printf("DCP: True Ultrawide requested %s, effective %s (%s, %dx%d, %s): %s\n",requested ? "on" : "off",
           effective ? "on" : "off",aspect_ratio->name,render_target.width,render_target.height,
           build ? build->label : "unknown game build",detail);
    return effective;
}
/* The hooks every taller target needs, checked before the render size is written: without them the game must render 16:9. */
static int true_aspect_possible(const DcpGameBuild *build, const DcpFeatureSites *located, uint64_t image_size, uint64_t entry) {
    if (!build || !build->true_ultrawide) return 0;
    if (!build->features_by_signature) return ultrawide_hooks_can_grow(image,image_size,entry,NULL);
    return located->ultrawide && ultrawide_hooks_can_grow(image,image_size,entry,&located->ultrawide_sites);
}
/* Vert+ for targets narrower than 16:9: True Ultrawide's hooks without its widened projection. */
static int install_true_aspect(int wanted, const DcpGameBuild *build, const DcpFeatureSites *located, uint64_t image_size,
                               uint64_t entry, uint8_t *stubs) {
    if (!wanted) return 0;
    const double growth=dcp_true_aspect_growth(aspect_ratio,&render_target);
    char hooks[400]="";
    ultrawide_hooks_set_growth((float)growth);
    if (build->features_by_signature)
        ultrawide_hooks_install_located(image,image_size,entry,&located->ultrawide_sites,stubs,ultrawide_hooks_stub_bytes(),1.0,hooks,sizeof(hooks));
    else ultrawide_hooks_install(image,image_size,entry,stubs,ultrawide_hooks_stub_bytes(),1.0,hooks,sizeof(hooks));
    const int effective=ultrawide_hooks_world_ready();
    printf("DCP: True Aspect Ratio %s (%s, %dx%d, %s): vertical x%.4f, horizontal unchanged; %s\n",effective ? "on" : "failed",
           aspect_ratio->name,render_target.width,render_target.height,build->label,growth,hooks[0] ? hooks : "hooks installed");
    return effective;
}
static int saved_camera_mode, saved_camera_zoom;
static int loader_camera_mode(void) { return saved_camera_mode; }
static int loader_camera_zoom(void) { return saved_camera_zoom; }

/* Advanced Camera shares True Ultrawide's camera view and frame commit hooks when they are in, otherwise installs that
 * world group alone at the same verified sites. Installed whatever the settings, so the Options menu can switch it live;
 * with Original and Dynamic every handler leaves the game's view as it is. Logs one line; 1 when available. */
static int install_advanced_camera(int wanted, const DcpGameBuild *build, const DcpFeatureSites *located, uint64_t image_size,
                                   uint64_t entry, uint8_t *world_stubs, const uint32_t *pointer_site,
                                   const char *pointer_failure, uint8_t *pointer_stubs, size_t pointer_stub_bytes,
                                   int live_settings) {
    static const UltrawideCameraBridge bridge = {advanced_camera_observe_camera, advanced_camera_settle,
                                                 advanced_camera_observe_bank,   advanced_camera_commit,
                                                 advanced_camera_presented,      advanced_camera_present_view_projection,
                                                 advanced_camera_shape,          advanced_camera_rows};
    char detail[440]="", hooks[400]="", pointer[240]="", controller[96]="";
    int installed=0;
    if (!wanted || !build) snprintf(detail,sizeof(detail),"not verified for this game build, the original camera stays");
    else if (ultrawide_hooks_world_ready()) {
        installed=1;
        snprintf(detail,sizeof(detail),"sharing the aspect ratio's camera view and frame commit hooks");
    } else if (build->features_by_signature) {
        if (!located->ultrawide) snprintf(detail,sizeof(detail),"camera sites not found (%s)",located->ultrawide_failure);
        else if (!ultrawide_hooks_install_world_located(image,image_size,entry,&located->ultrawide_sites,world_stubs,
                                                        ultrawide_hooks_stub_bytes(),hooks,sizeof(hooks)))
            snprintf(detail,sizeof(detail),"hooks not installed (%s)",hooks);
        else { installed=1; snprintf(detail,sizeof(detail),"%s, sites found by signature",hooks); }
    } else if (ultrawide_hooks_install_world(image,image_size,entry,world_stubs,ultrawide_hooks_stub_bytes(),hooks,sizeof(hooks))) {
        installed=1;
        snprintf(detail,sizeof(detail),"%s",hooks);
    } else snprintf(detail,sizeof(detail),"hooks not installed (%s)",hooks);
    if (installed) {
        advanced_camera_reset();
        advanced_camera_set_settings_source(live_settings ? dcpgpu_camera_mode : loader_camera_mode,
                                            live_settings ? dcpgpu_camera_zoom : loader_camera_zoom);
        const uint64_t vtable=advanced_camera_locate_controller_vtable(image,image_size);
        advanced_camera_set_controller_vtable(vtable ? (uint64_t)(uintptr_t)(image+vtable) : 0);
        if (vtable) snprintf(controller,sizeof(controller),"camera controller found");
        else snprintf(controller,sizeof(controller),"camera controller not found, scripted cameras unseen");
        character_highlight_set_unit_listener(advanced_camera_observe_unit);
        ultrawide_hooks_set_camera_bridge(&bridge);
        if (!pointer_site) snprintf(pointer,sizeof(pointer),"pointer draw not found (%s)",pointer_failure);
        else if (!advanced_camera_pointer_install(image,image_size,entry,*pointer_site,pointer_stubs,pointer_stub_bytes))
            snprintf(pointer,sizeof(pointer),"pointer draw hook refused");
        else snprintf(pointer,sizeof(pointer),"pointer draw hook installed");
        const uint32_t points=pointer_site ? pass_points_locate(image,image_size,*pointer_site) : 0;
        const size_t pointer_bytes=advanced_camera_pointer_stub_bytes();
        const int points_installed=points && pointer_stub_bytes>pointer_bytes &&
                                   pass_points_install(image,image_size,entry,points,pointer_stubs+pointer_bytes,pointer_stub_bytes-pointer_bytes);
        snprintf(pointer+strlen(pointer),sizeof(pointer)-strlen(pointer),", world indicators %s",
                 points_installed ? "follow the view" : "keep the game's places");
    }
    dcpgpu_set_feature(DCP_GPU_FEATURE_ADVANCED_CAMERA,installed);
    printf("DCP: Advanced Camera %s (%s): %s%s%s%s%s; camera mode %s, camera zoom %s%s\n",installed ? "available" : "unavailable",
           build ? build->label : "unknown game build",detail,installed ? "; " : "",pointer,installed ? "; " : "",controller,
           advanced_camera_mode_label(saved_camera_mode),advanced_camera_zoom_label(saved_camera_zoom),
           installed ? "" : " requested, original camera used");
    return installed;
}
static int overlay_archive(const char *archive, uint64_t length, const DcpFilePatch *patches, size_t count) {
    char guest[256];
    snprintf(guest,sizeof(guest),"/app0/%s",archive);
    RuntimeFilePatch *table=calloc(count ? count : 1,sizeof(*table));
    for (size_t i=0;table && i<count;++i) table[i]=(RuntimeFilePatch){patches[i].offset,patches[i].size,patches[i].data};
    const int overlaid=table && !runtime_file_overlay(guest,length,table,count);
    free(table);
    return overlaid;
}
/* The character-message text draws with libSceFont from the game's OpenType font, not the atlas: on Asia/Hong Kong that
 * font lacks the letters too. */
static void share_composed_glyphs(void) {
    static RuntimeComposedGlyph shared[LATIN_GLYPH_COUNT];
    size_t count=0;
    int cell=0;
    const DcpComposedGlyph *glyphs=dcp_text_composed_glyphs(&count,&cell);
    if (!glyphs || count>LATIN_GLYPH_COUNT) return;
    for (size_t i=0;i<count;++i) shared[i]=(RuntimeComposedGlyph){glyphs[i].code,glyphs[i].base,glyphs[i].alpha,glyphs[i].base_alpha};
    runtime_font_set_composed_glyphs(shared,count,cell);
}
static int install_cyrillic_glyphs(uint8_t *image, size_t size, const uint8_t *pages, CyrillicCells cells) {
    size_t count=0;
    const CyrillicMetrics *metrics=dcp_text_cyrillic_metrics(&count);
    return count==CYRILLIC_GLYPH_COUNT && cyrillic_glyphs_install(image,size,pages,cells,metrics);
}
/* A port-side Menu & Subtitles language: its translated message sheets served over the slot's archive. A build whose
 * font lacks the letters gets them in its glyph table; the sheets show Portuguese unaccented when the table cannot be
 * found, and Russian and Korean are not served at all. */
static void install_text_translation(const char *settings_file, const char *image_dir, const char *app0, uint8_t *image, size_t size,
                                     uint64_t entry, uint8_t *message_stubs, size_t message_stub_bytes) {
    char message[1024]="";
    uint64_t length=0;
    DcpFilePatch *patches=NULL;
    size_t count=0;
    unsigned cyrillic_probe=0;
    const CyrillicCells cyrillic=(CyrillicCells)dcp_text_cyrillic_cells(settings_file,image_dir,app0,&cyrillic_probe);
    const HangulGlyph *hangul_glyphs=NULL;
    size_t hangul_count=0;
    const unsigned hangul=cyrillic ? 0 : dcp_text_hangul_probe(settings_file,image_dir,app0,&hangul_glyphs,&hangul_count);
    const unsigned probe=cyrillic ? cyrillic_probe : hangul ? hangul : dcp_text_font_probe(settings_file,image_dir,app0);
    const uint8_t *glyph_pages=probe ? font_glyph_pages(image,size,(uint16_t)probe) : NULL;
    const uint8_t *glyph_page=font_glyph_page(image,size,glyph_pages,0);
    /* The Hangul cells are checked here, before anything is served: a table that cannot hold them leaves Korean native. */
    const int glyph_table=cyrillic ? cyrillic_glyphs_fit(image,size,glyph_pages,cyrillic)
                             : hangul ? hangul_glyphs_fit(image,size,glyph_pages,hangul_glyphs,hangul_count)
                                      : latin_glyphs_fit(image,size,glyph_page);
    int glyphs_composed=0, served=0;
    const char *archive=dcp_text_translation(settings_file,image_dir,app0,&length,&patches,&count,message,sizeof(message),
                                             glyph_table,&glyphs_composed);
    if (archive) {
        int hangul_installed=1;
        if (glyphs_composed && hangul &&
            !hangul_glyphs_install(image,size,glyph_pages,hangul_glyphs,hangul_count)) {
            hangul_installed=0;
            snprintf(message,sizeof(message),"Korean unavailable (the Hangul syllables could not be added to its glyph table), showing English");
        }
        if (hangul_installed) {
            if (!overlay_archive(archive,length,patches,count))
                snprintf(message,sizeof(message),"translation not installed (%s could not be overlaid)",archive);
            else {
                served=!hangul || glyphs_composed;
                if (glyphs_composed && cyrillic && !install_cyrillic_glyphs(image,size,glyph_pages,cyrillic))
                    printf("Menu & Subtitles: the Cyrillic letters could not be added to the glyph table\n");
                if (glyphs_composed && hangul) runtime_font_set_korean(1);
                if (glyphs_composed && !cyrillic && !hangul && latin_glyphs_install(image,size,glyph_page)) share_composed_glyphs();
                default_message_install(image,size,entry,dcp_text_default_bone,dcp_text_native_default_bone,message_stubs,message_stub_bytes);
            }
        }
    }
    /* The port's own lines are drawn with the same letters: without the translation they are English like the sheets. */
    if ((hangul || cyrillic) && !served) {
        boss_battle_text_set_language("english",0);
        comms_text_set_language("english",0);
    }
    const char *stage=dcp_text_stage_overlay(&length,&patches,&count);
    if (stage && !overlay_archive(stage,length,patches,count))
        printf("Menu & Subtitles: PT-BR visual skipped: %s could not be overlaid\n",stage);
    if (*message) printf("Menu & Subtitles: %s\n",message);
}
/* The game draws one of this client's players: the look it drew becomes what the room is told, once per change. */
static void appearance_local_seen(int slot, const AppearanceInstance *instance) {
    static _Atomic uintptr_t drawn[4];
    if (slot<0 || slot>=4) return;
    const uintptr_t key=(uintptr_t)instance+1;
    if (atomic_exchange(&drawn[slot],key)==key) return;
    appearance_session_set_local(slot,instance ? instance->recipe : NULL,instance ? instance->recipe_size : 0);
}
/* The overlay the translation registered for the archive, as patches the appearance builds on; empty when there is none. */
static DcpFilePatch *registered_patches(const char *archive, uint64_t *length, size_t *count) {
    char guest[256];
    snprintf(guest,sizeof(guest),"/app0/%s",archive);
    *count=runtime_file_overlay_describe(guest,length,NULL,0);
    if (!*length) return NULL;
    RuntimeFilePatch *view=calloc(*count ? *count : 1,sizeof(*view));
    DcpFilePatch *patches=calloc(*count ? *count : 1,sizeof(*patches));
    if (!view || !patches) { free(view); free(patches); *length=0; *count=0; return NULL; }
    runtime_file_overlay_describe(guest,length,view,*count);
    for (size_t i=0;i<*count;++i) patches[i]=(DcpFilePatch){view[i].offset,view[i].size,view[i].data};
    free(view);
    return patches;
}
static int extend_archive(const char *archive, uint64_t length, const DcpFilePatch *patches, size_t count) {
    char guest[256];
    snprintf(guest,sizeof(guest),"/app0/%s",archive);
    RuntimeFilePatch *table=calloc(count ? count : 1,sizeof(*table));
    for (size_t i=0;table && i<count;++i) table[i]=(RuntimeFilePatch){patches[i].offset,patches[i].size,patches[i].data};
    const int extended=table && !runtime_file_overlay_extend(guest,length,table,count);
    free(table);
    return extended;
}
static unsigned campaign_now(char *title, size_t title_size, char *dir, size_t dir_size) {
    return runtime_savedata_campaign(title,title_size,dir,dir_size);
}
/* Each customized character gets its own atlas entry, and only the hooked atlas-name sites hand it out, for that
 * character. Online, other players' looks arrive as recipes and are built into textures reserved here. */
static void install_custom_appearance(const char *image_dir, const char *app0, const char *user_dir, int online,
                                      uint8_t *image, uint64_t size, uint64_t entry, uint8_t *stubs, size_t stubs_size) {
    char message[4096]="";
    uint64_t length=0;
    DcpFilePatch *patches=NULL;
    size_t count=0;
    const AppearanceInstance *instances=NULL;
    size_t instance_count=0;
    uint64_t base_length=0;
    size_t base_count=0;
    DcpFilePatch *base=registered_patches("DRACRO.CPK",&base_length,&base_count);
    const char *archive=dcp_custom_appearance(image_dir,app0,user_dir,online,base_length,base,base_count,&length,&patches,&count,
                                              &instances,&instance_count,message,sizeof(message));
    free(base);
    if (*message) printf("Appearance runtime: %s\n",message);
    if (!archive) return;
    AppearanceSites sites;
    if (!stubs_size || !appearance_hooks_locate(image,size,&sites)) {
        printf("Appearance runtime: custom looks not used, the atlas sites of this build were not found\n");
        return;
    }
    if (!(base_length ? extend_archive(archive,length,patches,count) : overlay_archive(archive,length,patches,count))) {
        printf("Appearance runtime: custom looks not used, %s could not be overlaid\n",archive);
        return;
    }
    appearance_hooks_set_instances(instances,instance_count);
    appearance_hooks_set_campaign(campaign_now);
    if (!appearance_hooks_install(image,size,entry,&sites,stubs,stubs_size)) {
        appearance_hooks_set_instances(NULL,0);
        appearance_hooks_set_campaign(NULL);
        return;
    }
    if (online && dcp_remote_appearance_start(runtime_file_overlay_replace)) {
        appearance_hooks_set_online(dcp_remote_appearance_of,dcp_remote_appearance_serial,appearance_local_seen);
        appearance_hooks_set_remote_holds(dcp_remote_appearance_holds());
        appearance_session_enable(dcp_remote_appearance_set,dcp_remote_appearance_clear);
        printf("Appearance runtime: other players' looks enabled for Online Play\n");
    }
    printf("Appearance runtime: %zu custom character(s)\n",instance_count);
}
static void install_character_overrides(const char *build_key, const char *image_dir, const char *user_dir,
                                        uint8_t *image, uint64_t size, uint64_t entry, uint64_t player_update,
                                        uint8_t *stubs, size_t stubs_size) {
    char message[1024]="";
    const CharacterOverrideEntry *entries=NULL;
    const size_t count=dcp_character_overrides(image_dir,user_dir,&entries,message,sizeof(message));
    if (*message) printf("Character override: %s\n",message);
    if (!count || !entries) return;
    printf("Character stat overrides: loaded %zu custom character(s)\n",count);
    CharacterOverrideSites sites;
    if (!stubs_size || !player_update || !character_override_hooks_locate(image,size,&sites)) {
        printf("Character override unavailable for %s: stat recalculation sites not found\n",
               build_key && *build_key ? build_key : "unknown");
        return;
    }
    sites.player_update=player_update;
    character_override_hooks_set_entries(entries,count);
    character_override_hooks_set_campaign(campaign_now);
    if (!character_override_hooks_install(image,size,entry,&sites,stubs,stubs_size)) {
        character_override_hooks_set_entries(NULL,0);
        character_override_hooks_set_campaign(NULL);
        printf("Character override unavailable for %s: hook installation failed\n",
               build_key && *build_key ? build_key : "unknown");
    }
}
static const char *command_line(int argc, char **argv) {
#ifdef _WIN32
    (void)argc; (void)argv;
    return GetCommandLineA();
#else
    static char line[4096];
    size_t used=0;
    for (int i=0;i<argc && used<sizeof(line)-1;++i)
        used+=(size_t)snprintf(line+used,sizeof(line)-used,"%s%s",i ? " " : "",argv[i]);
    return line;
#endif
}
static uint32_t highlight_look(int slot, uint64_t record, int klass, int color, int owner) {
    if (owner==1) return dcp_remote_appearance_of(slot,klass,color) ? CHARACTER_HIGHLIGHT_REMOTE_CUSTOM : CHARACTER_HIGHLIGHT_NATIVE_LOOK;
    const AppearanceInstance *instance=appearance_instance_of_record(record,klass,color);
    return instance && instance->entry[0] ? character_highlight_custom_key(instance->entry) : CHARACTER_HIGHLIGHT_NATIVE_LOOK;
}
#ifdef _WIN32
#define LAUNCHER_RENDERER_NAMES "auto|software|direct3d11"
#else
#define LAUNCHER_RENDERER_NAMES "auto|software"
#endif
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    /* tools\build.ps1: the launcher's boot image builder on a prepared game folder, without starting anything. */
    if (argc == 4 && !strcmp(argv[1], "--prepare-image")) {
        char error[1024];
        if (dcp_build_boot_image(argv[2], argv[3], error, sizeof(error))) {
            fprintf(stderr, "Boot image failed: %s\n", error);
            return 1;
        }
        printf("Boot image written to %s\n", argv[3]);
        return 0;
    }
    /* --install and --check-game: headless, before the runtime, the launcher or any window exists. */
    {
        const int headless = dcp_headless_run(argc, argv);
        if (headless >= 0) return headless;
    }
#ifndef _WIN32
    /* Keep host heap objects handed to the guest (thread handles, TLS) in the
       non-PIE brk heap, i.e. below 1 TiB: the guest packs pointers into 40 bits. */
    mallopt(M_ARENA_MAX,1);
    mallopt(M_MMAP_THRESHOLD,32*1024*1024);
#endif
    /* The PS4 user range must stay free of host allocations (GPU driver, heaps). */
    runtime_memory_reserve();
#ifdef _WIN32
    /* The guest TCB needs one of the 64 TEB TLS slots before DLLs (Vulkan drivers) take them. */
    runtime_thread_tcb_offset();
    module_diagnostics_baseline();
#endif
    int cpu_only = 0, strict_imports = 0, check_imports = 0;
    unsigned timeout_seconds = 0;
    int skip_launcher = 0, force_launcher = 0, game_child = 0, headless = 0, original_archives = 0;
    const char *boot=NULL, *content_profile=NULL, *app0=NULL, *user_dir=NULL, *logs_dir=NULL, *log_file=NULL, *launcher_renderer=NULL;
    int first_option = 1;
    if (argc > 1 && strncmp(argv[1], "--", 2)) { boot = argv[1]; first_option = 2; }
    for (int i = first_option; i < argc; ++i) {
        if (!strcmp(argv[i], "--cpu-only")) cpu_only = 1;
        else if (!strcmp(argv[i], "--strict-imports")) strict_imports = 1;
        else if (!strcmp(argv[i], "--check-imports")) check_imports = 1;
        else if (!strcmp(argv[i], "--content-profile") && i+1<argc) content_profile=argv[++i];
        else if (!strcmp(argv[i], "--app0") && i+1<argc) app0=argv[++i];
        else if (!strcmp(argv[i], "--user") && i+1<argc) user_dir=argv[++i];
        else if (!strcmp(argv[i], "--logs") && i+1<argc) logs_dir=argv[++i];
        else if (!strcmp(argv[i], "--log") && i+1<argc) log_file=argv[++i];
        else if (!strcmp(argv[i], "--dcp-skip-launcher")) skip_launcher = 1;
        else if (!strcmp(argv[i], "--launcher")) force_launcher = 1;
        else if (!strcmp(argv[i], "--launcher-renderer")) {
            if (i+1>=argc || !dcp_launcher_renderer_known(argv[i+1])) {
                fprintf(stderr, "--launcher-renderer needs one of: %s\n", LAUNCHER_RENDERER_NAMES);
                return 1;
            }
            launcher_renderer=argv[++i];
        }
        else if (!strcmp(argv[i], "--dcp-game")) game_child = 1;
        else if (!strcmp(argv[i], "--timeout") && i+1<argc) timeout_seconds=(unsigned)strtoul(argv[++i],NULL,10);
        else if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--headless-original-archives")) original_archives = 1;
        else {
            fprintf(stderr, "Unknown option: %s\nUsage: %s [boot.bin] [--cpu-only] [--strict-imports] [--check-imports] [--content-profile file] [--app0 dir] [--user dir] [--logs dir] [--log file] [--dcp-skip-launcher] [--launcher] [--launcher-renderer %s] [--timeout seconds] [--headless [--headless-original-archives]]\n       %s --install <PKG or extracted game folder>\n       %s --check-game\n", argv[i], argv[0], LAUNCHER_RENDERER_NAMES, argv[0], argv[0]);
            return 1;
        }
    }
    if (headless && (cpu_only || check_imports || game_child)) {
        fprintf(stderr, "--headless runs the whole boot: it does not go with --cpu-only, --check-imports or --dcp-game\n");
        return 1;
    }
    if (original_archives && !headless) {
        fprintf(stderr, "--headless-original-archives needs --headless\n");
        return 1;
    }
    /* Headless boots end at the title or at this limit, on every platform. */
    if (headless && !timeout_seconds) timeout_seconds = 120;
    if (headless) {
#ifdef _WIN32
        _putenv("DCP_AUDIO=none");
#else
        setenv("DCP_AUDIO","none",1);
#endif
    }
    static DcpPaths paths;
    const DcpPathRequest request={boot,content_profile,app0,user_dir,logs_dir};
    if (!dcp_resolve_paths(&request,&paths)) fail(paths.error[0] ? paths.error : "cannot locate the game folders");
    boot=paths.boot; content_profile=paths.content_profile; app0=paths.app0; user_dir=paths.user_dir;
    static char settings_file[4200];
    snprintf(settings_file,sizeof(settings_file),"%s/dcp.ini",user_dir);
    char log_path[4200];
    static char log_folder[4200];
    snprintf(log_folder,sizeof(log_folder),"%s",paths.logs_dir);
    int log_started=0;
#ifdef _WIN32
    if (game_child) log_started=runtime_log_continue(log_file,log_path,sizeof(log_path));
#endif
    if (!log_started) log_started=runtime_log_start(paths.logs_dir,log_file,log_path,sizeof(log_path));
    if (log_started) {
        time_t now=time(NULL);
        char stamp[32];
        strftime(stamp,sizeof(stamp),"%Y-%m-%dT%H:%M:%S",localtime(&now));
        printf("[run] %s\n[run] %s\n[run] log %s\n[run] prepared root %s\n",stamp,command_line(argc,argv),log_path,app0);
        dcp_build_id_log();
        atexit(runtime_log_flush);
        runtime_log_set_detailed(dcp_detailed_logging(settings_file));
        runtime_log_install_cleanup();
        if (!dcp_logs_directory(paths.logs_dir,log_path,log_folder,sizeof(log_folder)))
            snprintf(log_folder,sizeof(log_folder),"%s",paths.logs_dir);
    } else fprintf(stderr,"Cannot create the log %s\n",log_file ? log_file : paths.logs_dir);
#ifdef _WIN32
    dcp_crash_dump_install();
    runtime_log_set_fatal_reporter(report_fatal_stop);
    AddVectoredExceptionHandler(1, vectored_fault);
    SetUnhandledExceptionFilter(unhandled_fault);
#endif
    dcpgpu_set_fatal_stop(runtime_log_fatal);
    if (game_child) {
        puts("Startup: game-only child process");
#ifdef _WIN32
        module_diagnostics_report_startup();
#endif
    } else log_cpu();
#ifndef _WIN32
    if (!cpu_only && !check_imports && !headless) dcp_video_backend_prepare(1);
#endif
    if (headless) puts("Startup: headless boot, no launcher, window, audio or controllers");
    if (!cpu_only && !check_imports && !game_child && !headless) {
        DcpGraphicsCheck check_graphics=cpu_usable;
        int game_process=0;
#ifdef _WIN32
        game_process=1;
#else
        renderer_settings_file=settings_file;
        check_graphics=system_usable;
#endif
        DcpLauncherConfig launcher={app0,paths.image_dir,user_dir,settings_file,log_folder,skip_launcher,force_launcher,check_graphics,
                                    game_process,log_started ? log_path : NULL,launcher_renderer};
        dcp_startup_phase("launcher handoff");
        DcpLauncherResult launched=dcp_launcher_run(&launcher);
        dcp_startup_phase("launcher returned");
        runtime_log_set_detailed(dcp_detailed_logging(settings_file));
        if (launched==DCP_LAUNCHER_QUIT) { runtime_log_mark_clean_exit(); exit(0); }
        if (launched==DCP_LAUNCHER_BLOCKED) exit(1);
#ifdef _WIN32
        if (launched==DCP_LAUNCHER_GAME_STARTED) {
            /* The game process appends to this log: nothing here may write to it once it runs. */
            puts("Launcher: the game process continues this log");
            runtime_log_flush();
            runtime_log_release();
            if (!dcp_resume_game_process()) {
                runtime_log_write_direct("Launcher: could not start the game process\n");
                exit(1);
            }
            exit(0);
        }
#endif
    }
    if (!check_imports) {
        char cause[160], advice[160], message[330];
        if (!cpu_usable(cause,sizeof(cause),advice,sizeof(advice))) {
            snprintf(message,sizeof(message),"%s %s",cause,advice);
            fail(message);
        }
    }
    if (!dcp_resolve_paths(&request,&paths)) fail(paths.error[0] ? paths.error : "cannot locate the game folders");
    boot=paths.boot; content_profile=paths.content_profile; app0=paths.app0;
    if (!check_imports) dcp_simulate_crash_from_environment();
    if (headless) runtime_pad_ignore_gamepads();
    else dcp_prepare_sdl_gamepad();
    DcpGameBuild game_build;
    const int known_build=dcp_game_build(paths.image_dir,&game_build);
    printf("DCP: game build %s\n",known_build ? game_build.label : "not a supported build");
    char build_key[64]="";
    if (known_build) snprintf(build_key,sizeof(build_key),"%s-%s",game_build.title_id,game_build.version);
    const char *pinned_build=getenv("DCP_GAME_BUILD");
    if (pinned_build && *pinned_build) {
        if (strcmp(pinned_build,build_key)) {
            char message[256];
            snprintf(message,sizeof(message),"DCP_GAME_BUILD is %s but the game image is %s",pinned_build,
                     known_build ? build_key : "not a supported build");
            fail(message);
        }
        printf("DCP: game build pinned by DCP_GAME_BUILD\n");
    }
    runtime_online_configure(settings_file,user_dir,known_build ? build_key : NULL);
    comms_session_register();
    const int discord_presence=!check_imports && !cpu_only && !headless && discord_presence_start(settings_file,app0);
    render_resolution=&dcp_resolutions[dcp_render_resolution(settings_file,paths.image_dir)];
    int display_width=0,display_height=0;
    if (!check_imports && !cpu_only && !headless && dcp_aspect_ratio_is_auto(settings_file,paths.image_dir))
        dcp_display_size(settings_file,&display_width,&display_height);
    aspect_ratio=&dcp_aspect_ratios[dcp_aspect_ratio_for(settings_file,paths.image_dir,display_width,display_height)];
    render_target=dcp_render_target(render_resolution,aspect_ratio);
    const int true_ultrawide_requested=dcp_true_ultrawide(settings_file);
    saved_camera_mode=dcp_camera_mode(settings_file);
    saved_camera_zoom=dcp_camera_zoom(settings_file);
    runtime_dcp_set_neo_mode(render_target.pro_memory);
    runtime_set_language(dcp_text_language(settings_file,paths.image_dir,app0));
    early_story_hint_set_portuguese(dcp_text_language_is_portuguese_brazil(settings_file,paths.image_dir,app0));
    {
        char text_key[64];
        unsigned cyrillic_probe=0;
        dcp_text_language_key(settings_file,paths.image_dir,app0,text_key,sizeof(text_key));
        const int kana_cyrillic=dcp_text_cyrillic_cells(settings_file,paths.image_dir,app0,&cyrillic_probe)==CYRILLIC_CELLS_KANA;
        boss_battle_text_set_language(text_key,kana_cyrillic);
        comms_text_set_language(text_key,kana_cyrillic);
    }
    runtime_pad_set_settings(settings_file);
    runtime_pad_set_rumble(dcp_controller_rumble(settings_file));
    runtime_pad_set_nintendo_controls(dcp_nintendo_controls(settings_file));
    runtime_cheats_set_slot_human(runtime_cheat_seat_human);
    {
        char atlas_table[4200];
        snprintf(atlas_table,sizeof(atlas_table),"%s/atlas-signatures.txt",paths.image_dir);
        character_highlight_set_look_resolver(highlight_look);
        if (character_highlight_load_table(atlas_table)<=0 && known_build && !check_imports) {
            char error[256];
            if (dcp_build_atlas_signatures(app0,paths.image_dir,error,sizeof(error))) character_highlight_load_table(atlas_table);
            else printf("Character Highlight: %s\n",error);
        }
        character_highlight_set_forward(discord_presence ? party_hook_observe_unit : NULL);
        runtime_cheats_set_player_observer(character_highlight_observe_unit);
    }
    runtime_cheats_set_online(runtime_online_play_enabled());
    runtime_cheats_set_use_sink(cheat_used);
    runtime_cheats_set_benefit_sink(cheat_benefit);
    runtime_integrity_recover();
    runtime_savedata_set_campaign_written(runtime_integrity_campaign_written);
    runtime_online_set_integrity_source(combat_statistics_party_integrity, runtime_online_active());
    runtime_cheats_start(dcp_saved_cheats(settings_file), dcp_saved_experience_multiplier(settings_file),
                         dcp_saved_movement_speed(settings_file), dcp_saved_damage_taken(settings_file),
                         dcp_saved_damage_multiplier(settings_file));
    const int voice_language=dcp_voice_language(settings_file);
    printf("Overlay compatibility: %s game process\n",game_child ? "separate" : "original");
    runtime_cheats_log_state(known_build && game_build.cheats);
    if (content_profile) {
        FILE *profile=fopen(content_profile,"rb");
        unsigned char data[28];
        if (!profile) fail("cannot open content profile");
        if (fread(data,1,sizeof(data),profile)!=sizeof(data) || fgetc(profile)!=EOF || memcmp(data,"DCPCONT1",8)) fail("invalid content profile");
        fclose(profile);
        uint32_t values[5];
        for (unsigned i=0;i<5;++i) {
            unsigned char *p=data+8+i*4;
            values[i]=(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
        }
        runtime_content_configure(values);
    }
    if (app0) {
        runtime_file_configure(app0, user_dir ? user_dir : "user");
        dcp_activate_text_language(settings_file,paths.image_dir,app0);
        if (original_archives) {
            char error[300];
            if (headless_boot_original_archives(app0,error,sizeof(error))<0) {
                char message[400];
                snprintf(message,sizeof(message),"original archives unavailable: %s",error);
                fail(message);
            }
        }
        char sfo[4096], id[16]="";
        snprintf(sfo,sizeof(sfo),"%s/sce_sys/param.sfo",app0);
        if (sfo_value(sfo,"INSTALL_DIR_SAVEDATA",id,sizeof(id),NULL) || sfo_value(sfo,"TITLE_ID",id,sizeof(id),NULL))
            runtime_savedata_configure(id);
        trophy_runtime_configure(app0, user_dir ? user_dir : "user");
    }
    dcpgpu_register_kernel();
#ifdef _WIN32
    SYSTEM_INFO system_info; GetSystemInfo(&system_info); page_size = system_info.dwPageSize;
    if (getenv("DCP_STRICT_HANDLES")) {
        PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY strict={0};
        strict.RaiseExceptionOnInvalidHandleReference=1;
        strict.HandleExceptionsPermanentlyEnabled=1;
        if (!SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy,&strict,sizeof(strict)))
            fprintf(stderr,"DCP_STRICT_HANDLES: policy not set (%lu)\n",GetLastError());
    }
    (void)timeout_seconds; /* no watchdog on Windows */
#else
    page_size = (size_t)sysconf(_SC_PAGESIZE);
    struct sigaction sa = {0}; sa.sa_sigaction = fault; sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGILL, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    Dl_info self_info;
    if (dladdr((void *)main,&self_info)) exe_base=(uintptr_t)self_info.dli_fbase;
    struct sigaction dump = {0}; dump.sa_sigaction = thread_dump; dump.sa_flags = SA_SIGINFO|SA_RESTART;
    sigemptyset(&dump.sa_mask); sigaction(SIGUSR2, &dump, NULL);
    struct sigaction alarm_action = {0}; alarm_action.sa_sigaction = watchdog; alarm_action.sa_flags = SA_SIGINFO;
    sigemptyset(&alarm_action.sa_mask); sigaction(SIGALRM, &alarm_action, NULL);
    /* A peer closing the lobby's TLS stream (or a router's UPnP answer) must fail the write, not kill the process. */
    struct sigaction ignore_pipe = {0}; ignore_pipe.sa_handler = SIG_IGN;
    sigemptyset(&ignore_pipe.sa_mask); sigaction(SIGPIPE, &ignore_pipe, NULL);
    /* 0 disables the watchdog; a headless boot reports its own timeout first and keeps this as the backstop. */
    alarm(headless ? timeout_seconds+30 : timeout_seconds);
#endif
    FILE *f = fopen(boot, "rb");
    if (!f) fail("cannot open boot file; install the game from the launcher first");
    static BootTables boot_tables;
    const char *boot_error = boot_tables_read_header(f, &boot_tables);
    if (boot_error) fail(boot_error);
    dcp_startup_phase("runtime initialization");
    runtime_start(strict_imports ? 0 : boot_tables.capabilities);
    if ((boot_error = boot_tables_read_tables(f, page_size, &boot_tables))) fail(boot_error);
    const uint64_t size = boot_tables.size, entry = boot_tables.entry, ns = boot_tables.segment_count;
    const uint64_t nr = boot_tables.reloc_count, nb = boot_tables.binding_count, procparam = boot_tables.procparam;
    import_count = boot_tables.import_count;
    const int native_libc = !strict_imports && (boot_tables.capabilities & 1);
    const uint64_t *main_tls = boot_tables.main_tls;
    uint64_t *bindings = boot_tables.bindings, *binding_kinds = boot_tables.binding_kinds;
    Segment *segments = boot_tables.segments;
    Reloc *relocs = boot_tables.relocs;
    names = boot_tables.names;
    module_count = boot_tables.module_count;
    memcpy(modules, boot_tables.modules, sizeof(modules));
    const int ultrawide_wanted=true_ultrawide_requested && dcp_true_ultrawide_applies(aspect_ratio) &&
                               known_build && game_build.true_ultrawide;
    /* Advanced Camera uses True Ultrawide's camera view and frame commit sites, verified wherever those are. */
    const int advanced_camera_wanted=known_build && game_build.true_ultrawide;
    const int world_hooks_wanted=ultrawide_wanted || advanced_camera_wanted;
    const size_t cheat_stub_bytes = runtime_cheat_hooks_stub_bytes();
    const size_t save_stub_bytes = startup_save_hook_stub_bytes();
    const size_t voice_stub_bytes = voice_hooks_stub_bytes();
    const size_t system_type_stub_bytes = system_type_hook_stub_bytes();
    const size_t party_stub_bytes = party_hook_stub_bytes();
    const size_t ultrawide_stub_bytes = world_hooks_wanted ? ultrawide_hooks_stub_bytes() : 0;
    const size_t exit_game_stub_bytes = known_build && game_build.exit_game ? exit_game_hook_stub_bytes() : 0;
    const int skip_intro_requested=skip_intro_wanted(dcp_skip_intro(settings_file));
    const size_t skip_intro_stub_area = known_build && (skip_intro_requested || headless) ? skip_intro_stub_bytes() : 0;
    const int gallery_unlock_requested=gallery_unlock_wanted(dcp_unlock_gallery(settings_file));
    const size_t gallery_unlock_stub_area = known_build && game_build.unlock_gallery && gallery_unlock_requested ? gallery_unlock_stub_bytes() : 0;
    const int early_story_requested=dcp_early_story_online(settings_file);
    const size_t early_story_stub_area = known_build && runtime_online_active() ? early_story_online_stub_bytes() : 0;
    const int online_play = runtime_online_play_enabled() || runtime_online_active();
    const size_t boss_battle_stub_area = known_build ? boss_battle_stub_bytes() : 0;
    const unsigned endgame_requested=endgame_unlocks_wanted(dcp_endgame_unlocks(settings_file));
    const size_t endgame_stub_area = known_build && endgame_requested ? endgame_unlocks_stub_bytes() : 0;
    const size_t kraken_fix_stub_area = known_build ? kraken_fix_stub_bytes() : 0;
    const int touchscreen_direct_touch=dcp_touchscreen_direct_touch(settings_file);
    const size_t touch_absolute_stub_area = known_build && touchscreen_direct_touch ? touch_absolute_stub_bytes() : 0;
    const size_t native_frames_stub_area = known_build ? native_frames_stub_bytes() : 0;
    const int lzcnt_rewrite = lzcnt_compat_needed(isa_host_features()) || getenv("DCP_EMULATE_LZCNT");
    const size_t lzcnt_stub_bytes = lzcnt_rewrite ? lzcnt_compat_stub_bytes() : 0;
    const size_t message_stub_offset = cheat_stub_bytes + save_stub_bytes + voice_stub_bytes + system_type_stub_bytes +
                                       ultrawide_stub_bytes + lzcnt_stub_bytes + party_stub_bytes + exit_game_stub_bytes + skip_intro_stub_area +
                                       gallery_unlock_stub_area + early_story_stub_area + boss_battle_stub_area + endgame_stub_area +
                                       kraken_fix_stub_area + touch_absolute_stub_area + native_frames_stub_area;
    const size_t appearance_stub_area = known_build ? appearance_hooks_stub_bytes() : 0;
    const size_t comms_stub_area = known_build && runtime_online_active() ? comms_bridge_stub_bytes() : 0;
    const size_t character_override_stub_area = known_build ? character_override_hooks_stub_bytes() : 0;
    const size_t combat_stub_offset = message_stub_offset + default_message_stub_bytes() + appearance_stub_area +
                                      comms_stub_area + character_override_stub_area;
    const size_t combat_stub_area = known_build ? combat_hook_stub_bytes() : 0;
    const size_t camera_pointer_stub_offset = combat_stub_offset + combat_stub_area;
    const size_t camera_pointer_stub_area = advanced_camera_wanted ? advanced_camera_pointer_stub_bytes() + pass_points_stub_bytes() : 0;
    const size_t ai_cooking_stub_offset = camera_pointer_stub_offset + camera_pointer_stub_area;
    const size_t ai_cooking_stub_area = known_build ? ai_cooking_stub_bytes(build_key) : 0;
    const size_t party_pass_guard_stub_offset = ai_cooking_stub_offset + ai_cooking_stub_area;
    const size_t party_pass_guard_stub_area = known_build && runtime_online_active() ? party_pass_guard_stub_bytes() : 0;
    const size_t cooking_timer_stub_offset = party_pass_guard_stub_offset + party_pass_guard_stub_area;
    const size_t cooking_timer_stub_area = known_build ? cooking_timer_stub_bytes(build_key) : 0;
    const size_t hook_bytes = round_page(cooking_timer_stub_offset + cooking_timer_stub_area);
    const size_t ultrawide_bytes = ultrawide_wanted ? page_size : 0;
    /* the hook stubs and the widened extents follow the image, within a jump and a rip displacement of it */
    image = allocate(round_page(size) + hook_bytes + ultrawide_bytes);
    if (fread(image, 1, size, f) != size || fgetc(f) != EOF) fail("incorrect memory image size");
    fclose(f);
    if (runtime_memory_prepare()) {
#ifdef _WIN32
        MessageBoxW(NULL,L"Dragon's Crown Pro could not reserve or commit guest memory. Freeing virtual memory or disk space for the page file may help. Your saved data has not been opened.",
                    L"Dragon's Crown Pro - memory unavailable",MB_OK|MB_ICONERROR);
#endif
        fail("guest memory unavailable before starting GPU or game threads");
    }
    if (headless && !dcpgpu_available()) fail("--headless needs the video core");
    if (!cpu_only && !dcpgpu_available()) puts("GPU: no video core in this build; running CPU-side only");
    else if (!cpu_only) {
        char title[128]="Dragon's Crown Pro", serial[16]="UNKNOWN", sfo[4096];
        uint32_t attributes=0;
        snprintf(sfo,sizeof(sfo),"%s/sce_sys/param.sfo",app0 ? app0 : ".");
        sfo_value(sfo,"TITLE",title,sizeof(title),NULL);
        sfo_value(sfo,"TITLE_ID",serial,sizeof(serial),NULL);
        sfo_value(sfo,"ATTRIBUTE",NULL,0,&attributes);
        uint64_t sdk=0;
        if (procparam) memcpy(&sdk,image+procparam+16,8); /* procparam: size, magic, count, sdk_version */
        uint32_t features=0;
        if (known_build) {
            if (game_build.resolution_site_count || game_build.resolution_by_signature) features|=DCP_GPU_FEATURE_RENDER_RESOLUTION;
            if (game_build.true_ultrawide) features|=DCP_GPU_FEATURE_TRUE_ULTRAWIDE;
            if (game_build.voice_language &&
                (dcp_voice_language_resources(app0,DCP_VOICE_ENGLISH) || dcp_voice_language_resources(app0,DCP_VOICE_JAPANESE)))
                features|=DCP_GPU_FEATURE_VOICE_LANGUAGE;
            if (game_build.unlock_gallery) features|=DCP_GPU_FEATURE_UNLOCK_GALLERY;
            if (boss_battle_build_listed(build_key) || boss_battle_build_searched(build_key)) features|=DCP_GPU_FEATURE_BOSS_BATTLE;
        }
        DcpGpuConfig gpu={title,serial,user_dir,settings_file,(uint32_t)sdk,attributes,1920,1080,features,headless};
        gpu_enabled=1; /* page tracking starts while the rasterizer registers guest memory */
        if (dcpgpu_init(&gpu)) fail("GPU initialization failed");
        printf("GPU: %s ready; SDK 0x%08x, %u HLE symbols\n",headless ? "Null renderer" : "window and presenter",(unsigned)sdk,
               dcpgpu_symbol_count());
#ifdef _WIN32
        module_diagnostics_report();
#endif
    }
    unsigned char *traps = allocate(round_page((import_count + 1) * 32));
    unsigned char *data_traps = allocate((import_count + 1) * page_size);
    protect(data_traps, (import_count + 1) * page_size, 0);
    for (uint64_t i = 0; i < import_count; ++i) {
        unsigned char *t = traps + i * 32;
        /* SysV: mov edi, index; movabs rax, handler; jmp rax. No fake return values. */
        uint32_t index = (uint32_t)i;
        uintptr_t handler = (uintptr_t)unresolved;
        t[0] = 0x48; t[1] = 0x89; t[2] = 0xfe; /* mov rsi,rdi: preserve arg0 */
        t[3] = 0xbf; memcpy(t + 4, &index, 4);
        t[8] = 0x48; t[9] = 0xb8; memcpy(t + 10, &handler, 8);
        t[18] = 0xff; t[19] = 0xe0;
    }
    unsigned char *game_imports=calloc(import_count ? import_count : 1,1);
    if (!game_imports) fail("allocation failed");
    for (uint64_t i=0;i<nr;++i) {
        if (relocs[i].kind!=1) continue;
        int in_module=0;
        for (uint64_t m=0;m<module_count;++m)
            if (relocs[i].target>=modules[m].base && relocs[i].target-modules[m].base<modules[m].size) in_module=1;
        if (!in_module) game_imports[relocs[i].value]=1;
    }
    runtime_online_check_imports((const char (*)[128])names,game_imports,import_count,runtime_resolve);
    free(game_imports);
    for (uint64_t i = 0; i < nr; ++i) {
        uintptr_t value = relocs[i].kind == 2 ? (uintptr_t)(data_traps + page_size * relocs[i].value + relocs[i].addend)
                        : relocs[i].kind == 1 ? (uintptr_t)(traps + 32 * relocs[i].value)
                        : (uintptr_t)image + relocs[i].value;
        if (relocs[i].kind) {
            uintptr_t resolved = runtime_resolve(names[relocs[i].value], relocs[i].kind == 2);
            if (resolved) value = resolved + relocs[i].addend;
            else if (native_libc && bindings[relocs[i].value]) {
                uint64_t address=bindings[relocs[i].value];
                if (binding_kinds[relocs[i].value]!=relocs[i].kind || !mapped(segments,ns,address,relocs[i].addend+1)) fail("native export kind/range mismatch");
                value=(uintptr_t)image+address+relocs[i].addend;
            }
        }
        memcpy(image + relocs[i].target, &value, 8);
    }
    dcp_startup_phase("imports resolved");
    /* A supported build without tables has its sites found now, in the image as the game shipped it, before any patch. */
    DcpFeatureSites located;
    DcpPartySites party_sites;
    int party_located=0;
    char party_failure[192]="";
    DcpExitGameSites exit_game_sites;
    int exit_game_located=0;
    char exit_game_failure[192]="";
    DcpEarlyStorySites early_story_sites;
    int early_story_located=0;
    char early_story_failure[192]="";
    DcpVoiceSites voice_sites;
    int voice_located=0;
    char voice_failure[192]="";
    uint32_t camera_pointer_site=0;
    int camera_pointer_located=0;
    char camera_pointer_failure[192]="";
    AiCookSites ai_cooking_sites;
    const char *ai_cooking_failure="not a supported build";
    CookingTimerSite cooking_timer_site;
    const char *cooking_timer_failure="not a supported build";
    {
        DcpExecRange ranges[64];
        size_t range_count=0;
        for (uint64_t i=0;i<ns && range_count<64;++i)
            if (segments[i].flags&1) { ranges[range_count].begin=segments[i].address; ranges[range_count].end=segments[i].address+segments[i].size; ++range_count; }
        const DcpImageView view={image,size,ranges,range_count};
        dcp_resolve_features(known_build ? &game_build : NULL,&view,runtime_cheats_hooks_wanted(1),world_hooks_wanted,&located);
        if (advanced_camera_wanted)
            camera_pointer_located=dcp_resolve_camera_pointer(&game_build,&view,&camera_pointer_site,camera_pointer_failure,
                                                              sizeof(camera_pointer_failure));
        if (known_build && voice_language!=DCP_VOICE_DEFAULT)
            voice_located=dcp_resolve_voice_language(&game_build,&view,&voice_sites,voice_failure,sizeof(voice_failure));
        if (known_build) {
            party_located=dcp_resolve_party(&game_build,&view,&party_sites,party_failure,sizeof(party_failure));
        }
        if (known_build)
            exit_game_located=dcp_resolve_exit_game(&game_build,&view,&exit_game_sites,exit_game_failure,sizeof(exit_game_failure));
        if (known_build)
            early_story_located=dcp_resolve_early_story(&game_build,&view,&early_story_sites,early_story_failure,sizeof(early_story_failure));
        if (known_build) ai_cooking_failure=ai_cooking_locate(image,size,build_key,&ai_cooking_sites);
        if (known_build) cooking_timer_failure=cooking_timer_locate(image,size,build_key,&cooking_timer_site);
    }
    if (check_imports) {
        /* Lists every import the game would stop at, without running it (needs the GPU
         * library: without --cpu-only its symbols are registered above). */
        unsigned char *checked=calloc(import_count ? import_count : 1,1);
        if (!checked) fail("allocation failed");
        uint64_t missing=0;
        for (uint64_t i=0;i<nr;++i) {
            uint64_t index=relocs[i].value;
            if (!relocs[i].kind || checked[index]) continue;
            checked[index]=1;
            if (runtime_resolve(names[index],relocs[i].kind==2) || (native_libc && bindings[index])) continue;
            printf("MISSING: %s (%s)\n",names[index],runtime_import_name(names[index]));
            ++missing;
        }
        printf("Imports: %" PRIu64 " missing\n",missing);
        runtime_log_flush();
        _exit(missing ? 1 : 0); /* no destructors: GPU threads are running */
    }
    int true_aspect_wanted=dcp_true_aspect_ratio(settings_file) && dcp_true_aspect_applies(aspect_ratio);
    if (true_aspect_wanted && !true_aspect_possible(known_build ? &game_build : NULL,&located,size,entry)) {
        printf("DCP: True Aspect Ratio not available for this game build, 16:9 used instead of %s\n",aspect_ratio->name);
        true_aspect_wanted=0;
        aspect_ratio=&dcp_aspect_ratios[0];
        render_target=dcp_render_target(render_resolution,aspect_ratio);
    }
    if (render_resolution!=&dcp_resolutions[0] || aspect_ratio!=&dcp_aspect_ratios[0]) {
        char error[320];
        if (!known_build) fail_running("render resolution and aspect ratio need a supported game build");
        const DcpResolutionSite *sites=game_build.resolution_sites;
        size_t site_count=game_build.resolution_site_count;
        DcpResolutionSite found_sites[DCP_RENDER_SIZE_SIGNATURE_COUNT];
        if (site_count==0 && game_build.resolution_by_signature) {
            DcpResolutionSignatureResult results[DCP_RENDER_SIZE_SIGNATURE_COUNT];
            site_count=DCP_RENDER_SIZE_SIGNATURE_COUNT;
            if (!dcp_find_resolution_sites(image,size,dcp_render_size_signatures,site_count,found_sites,results)) {
                char message[400];
                snprintf(message,sizeof(message),"render resolution sites do not match game build %s",game_build.label);
                fail_running(message);
            }
            sites=found_sites;
        }
        if (site_count==0)
            fail_running("render resolution and aspect ratio are not available for this game build");
        if (!dcp_apply_resolution(image,size,sites,site_count,
                                  &render_target,error,sizeof(error))) {
            char message[400];
            snprintf(message,sizeof(message),"%s, game build %s",error,game_build.label);
            fail_running(message);
        }
    }
    if (lzcnt_rewrite) {
        const char *rewritten_build="";
        uint8_t *lzcnt_stubs=image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes;
        LzcntCompatStatus status=lzcnt_compat_install(image,size,entry,lzcnt_stubs,lzcnt_stub_bytes,&rewritten_build);
        char located_build[160];
        if (status==LZCNT_COMPAT_UNKNOWN_IMAGE && known_build) {
            uint32_t offsets[LZCNT_SITE_COUNT];
            status=lzcnt_compat_locate(image,size,offsets);
            if (status==LZCNT_COMPAT_OK)
                status=lzcnt_compat_apply(image,size,offsets,lzcnt_shapes,LZCNT_SITE_COUNT,lzcnt_stubs,lzcnt_stub_bytes);
            snprintf(located_build,sizeof(located_build),"%s, sites found by signature",game_build.label);
            rewritten_build=located_build;
        }
        if (status!=LZCNT_COMPAT_OK) {
            char message[330];
            snprintf(message,sizeof(message),"This processor lacks LZCNT, and this game executable cannot be adapted to it: %s.",
                     lzcnt_compat_status_text(status));
            fail_running(message);
        }
        printf("LZCNT: rewritten at %d sites (%s)\n",LZCNT_SITE_COUNT,rewritten_build);
    }
    if (runtime_cheats_hooks_wanted(known_build && game_build.cheats)) {
        if (!game_build.features_by_signature) runtime_cheat_hooks_install(image,size,entry,image+round_page(size),hook_bytes);
        else if (located.cheats) runtime_cheat_hooks_install_located(image,size,entry,&located.cheat_sites,image+round_page(size),hook_bytes);
        else printf("Cheats: unavailable, %s\n",located.cheat_failure);
    }
    if (known_build) startup_save_hook_install(image,size,entry,image+round_page(size)+cheat_stub_bytes,hook_bytes-cheat_stub_bytes);
    if (known_build && game_build.voice_language && voice_language!=DCP_VOICE_DEFAULT) {
        const unsigned voice_banks=dcp_voice_language_resources(app0,voice_language);
        voice_hooks_configure(voice_language,voice_banks);
        if (!voice_banks) printf("Voice Language: no %s voice banks in this game's DRACRO.CPK, the game's own voices play\n",
                                 dcp_voice_language_key(voice_language));
        else if (!voice_located) printf("Voice Language: unavailable, %s\n",voice_failure);
        else voice_hooks_install(image,size,entry,&voice_sites,image+round_page(size)+cheat_stub_bytes+save_stub_bytes,
                                 voice_stub_bytes);
    }
    voice_hooks_log_ready(known_build ? build_key : NULL,voice_language);
    if (known_build && runtime_online_active())
        system_type_hook_install(image,size,entry,image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes,
                                 system_type_stub_bytes,runtime_online_system_type);
    if (known_build && runtime_online_active() && !runtime_cheats_hooks_wanted(1)) {
        if (party_located) {
            if (party_hook_install_located(image,size,entry,&party_sites,
                                           image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes,
                                           party_stub_bytes))
                party_hook_add_unit_listener(character_highlight_observe_local_unit);
        } else printf("Party: not reported, %s\n",party_failure);
    }
    const int skip_intro_applied=skip_intro_install(image,size,entry,known_build ? build_key : NULL,skip_intro_requested,
                                                    image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes,
                                                    skip_intro_stub_area);
    if (headless && !skip_intro_requested && known_build)
        skip_intro_observe_title(image,size,build_key,
                                 image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes,
                                 skip_intro_stub_area);
    const int gallery_unlock_applied=gallery_unlock_install(image,size,entry,known_build && game_build.unlock_gallery ? build_key : NULL,
                                                            gallery_unlock_requested,
                                                            image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area,
                                                            gallery_unlock_stub_area);
    item_attack_cap_install(image,size,known_build ? build_key : NULL);
    const int japanese_menu_buttons=menu_buttons_wanted(dcp_japanese_menu_buttons(settings_file));
    const int menu_buttons_applied=menu_buttons_install(image,size,known_build ? build_key : NULL,japanese_menu_buttons);
    exit_game_set_accept_east(japanese_menu_buttons && menu_buttons_applied);
    const unsigned skip_applied=skip_offers_install(image,size,known_build ? build_key : NULL,
                                                    skip_offers_wanted(dcp_skip_offers(settings_file)));
    if (known_build && game_build.exit_game) {
        if (exit_game_located) {
            exit_game_set_handler(dcpgpu_request_close);
            exit_game_hook_install_located(image,size,entry,&exit_game_sites,
                                           image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes,
                                           exit_game_stub_bytes);
        } else printf("Exit Game: unavailable, %s\n",exit_game_failure);
    }
    const char *early_story_unavailable=!known_build?"the build is not supported":!runtime_online_active()?"Online Play is not active":NULL;
    if (known_build && runtime_online_active()) {
        if (!early_story_located) {
            printf("Early Story Online: not active, %s\n",early_story_failure);
            early_story_unavailable=early_story_failure;
        } else if (early_story_online_install(image,size,entry,&early_story_sites,
                                            image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area+gallery_unlock_stub_area,
                                            early_story_stub_area))
            early_story_set_hosting(early_story_requested);
        else early_story_unavailable="its hooks were not installed";
    } else if (known_build && early_story_requested) printf("Early Story Online: off, Online Play is not active\n");
    early_story_online_log_configuration(early_story_requested,dcp_early_story_online_source(settings_file),online_play,early_story_unavailable);
    boss_battle_set_enabled(dcp_enable_boss_battle(settings_file));
    boss_battle_set_save_guard(runtime_savedata_isolate,runtime_savedata_release);
    boss_battle_record_configure(user_dir);
    boss_battle_telemetry_service_start(settings_file,user_dir,dcp_share_boss_battle_statistics(settings_file),
                                        runtime_online_play_enabled() && dcp_leaderboards_publish(settings_file));
    boss_battle_online_set_room_handoff(early_story_session_room_handoff);
    const int boss_scene_installed = boss_battle_install(image,size,entry,known_build ? build_key : NULL,online_play,early_story_located ? &early_story_sites : NULL,
                        image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area+gallery_unlock_stub_area+early_story_stub_area,
                        boss_battle_stub_area);
    if (!boss_scene_installed)
        printf("Combat Statistics: unavailable: the scene hook it follows adventures with is not installed\n");
    else if (combat_hook_install(image,size,entry,known_build ? build_key : NULL,image+round_page(size)+combat_stub_offset,
                                 combat_stub_area))
        combat_statistics_service_start(settings_file,user_dir,runtime_online_play_enabled());
    const unsigned endgame_applied=endgame_unlocks_install(image,size,entry,known_build ? build_key : NULL,endgame_requested,
                                                           image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area+gallery_unlock_stub_area+early_story_stub_area+boss_battle_stub_area,
                                                           endgame_stub_area);
    kraken_fix_set_observer(runtime_kraken_null_mast);
    kraken_fix_install(image,size,entry,known_build ? build_key : NULL,
                       image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area+gallery_unlock_stub_area+early_story_stub_area+boss_battle_stub_area+endgame_stub_area,
                       kraken_fix_stub_area);
    if (party_pass_guard_stub_area)
        party_pass_guard_install(image,size,entry,known_build ? build_key : NULL,image+round_page(size)+party_pass_guard_stub_offset,
                                 party_pass_guard_stub_area);
    if (!touchscreen_direct_touch) puts("Touchscreen mode: PS4 Touchpad");
    else touch_absolute_install(image,size,entry,known_build ? build_key : NULL,
                                image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area+gallery_unlock_stub_area+early_story_stub_area+boss_battle_stub_area+endgame_stub_area+kraken_fix_stub_area,
                                touch_absolute_stub_area);
    const int native_frames_target=gpu_enabled ? dcpgpu_native_frames_target() : 1;
    native_frames_set_timing(native_frames_now,native_frames_sleep);
    if (known_build && native_frames_target>1 &&
        native_frames_install(image,size,entry,build_key,native_frames_target,
                              image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes+ultrawide_stub_bytes+lzcnt_stub_bytes+party_stub_bytes+exit_game_stub_bytes+skip_intro_stub_area+gallery_unlock_stub_area+early_story_stub_area+boss_battle_stub_area+endgame_stub_area+kraken_fix_stub_area+touch_absolute_stub_area,
                              native_frames_stub_area)) {
        dcpgpu_native_frames_activate(native_frames_target);
        boss_battle_telemetry_set_frames_per_tick(native_frames_target);
    }
    else if (!known_build && native_frames_target>1) puts("Native frames: unavailable for an unknown game build; frames above 60 FPS are repeated");
    printf("DCP: render resolution %dx%d (%s)%s\n",render_target.width,render_target.height,render_resolution->key,
           render_target.pro_memory ? ", PS4 Pro memory path" : "");
    printf("DCP: Aspect ratio: %s, render target %dx%d\n",aspect_ratio->name,render_target.width,render_target.height);
    const int ultrawide_effective=install_true_ultrawide(true_ultrawide_requested,known_build ? &game_build : NULL,&located,size,entry,
                           ultrawide_bytes ? round_page(size)+hook_bytes : 0,
                           image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes);
    const int true_aspect_effective=install_true_aspect(true_aspect_wanted,known_build ? &game_build : NULL,&located,size,entry,
                           image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes);
    install_advanced_camera(advanced_camera_wanted,known_build ? &game_build : NULL,&located,size,entry,
                            image+round_page(size)+cheat_stub_bytes+save_stub_bytes+voice_stub_bytes+system_type_stub_bytes,
                            camera_pointer_located ? &camera_pointer_site : NULL,camera_pointer_failure,
                            image+round_page(size)+camera_pointer_stub_offset,camera_pointer_stub_area,gpu_enabled);
    ai_cooking_set_enabled(dcp_ai_companion_cooking(settings_file));
    dcpgpu_set_feature(DCP_GPU_FEATURE_AI_COMPANION_COOKING,
                       ai_cooking_stub_area && ai_cooking_install(image,size,entry,build_key,online_play,
                                                                  ai_cooking_failure ? NULL : &ai_cooking_sites,ai_cooking_failure,
                                                                  image+round_page(size)+ai_cooking_stub_offset,ai_cooking_stub_area));
    cooking_timer_set_enabled(dcp_stop_cooking_timer(settings_file));
    cooking_assist_wire(cheat_used, runtime_cheat_used_party);
    dcpgpu_set_feature(DCP_GPU_FEATURE_STOP_COOKING_TIMER,
                       cooking_timer_stub_area && cooking_timer_install(image,size,entry,build_key,online_play,ai_cooking_available(),
                                                                        cooking_timer_failure ? NULL : &cooking_timer_site,
                                                                        cooking_timer_failure,
                                                                        image+round_page(size)+cooking_timer_stub_offset,
                                                                        cooking_timer_stub_area));
    if (app0) install_text_translation(settings_file,paths.image_dir,app0,image,size,entry,image+round_page(size)+message_stub_offset,
                                       default_message_stub_bytes());
    if (app0) install_custom_appearance(paths.image_dir,app0,user_dir ? user_dir : "user",runtime_online_active(),image,size,entry,
                                        image+round_page(size)+message_stub_offset+default_message_stub_bytes(),appearance_stub_area);
    if (comms_stub_area) {
        CommsBridgeSites comms_sites;
        if (!party_located) printf("Comms Wheel: not active, the player unit tick was not located\n");
        else if (!comms_bridge_locate(image,size,&comms_sites)) printf("Comms Wheel: not active, the greeting balloon was not located\n");
        else if (comms_bridge_install(image,size,entry,&comms_sites,image+round_page(size)+message_stub_offset+default_message_stub_bytes()+appearance_stub_area,comms_stub_area))
            party_hook_add_unit_listener(comms_bridge_unit_tick);
    }
    if (character_override_stub_area) {
        install_character_overrides(build_key,paths.image_dir,user_dir ? user_dir : "user",image,size,entry,
                                    party_located ? party_sites.tick : 0,
                                    image+round_page(size)+message_stub_offset+default_message_stub_bytes()+appearance_stub_area+comms_stub_area,
                                    character_override_stub_area);
    }
    const DcpRunSettings run_settings={known_build ? game_build.label : NULL,runtime_online_play_enabled(),
                                       render_target.width,render_target.height,render_resolution->key,aspect_ratio->name,
                                       ultrawide_effective,skip_applied,skip_intro_applied,japanese_menu_buttons && menu_buttons_applied,gallery_unlock_applied,
                                       endgame_applied,true_aspect_effective};
    dcp_startup_phase("patches installed");
    dcp_log_settings_summary(settings_file,paths.image_dir,app0,&run_settings);
#ifdef _WIN32
    printf("Guest TCB loads redirected to the TEB TLS slot: %" PRIu64 "\n", patch_tcb_loads(segments, ns));
#endif
    protect(traps, round_page((import_count + 1) * 32), 5);
    protect(image, round_page(size), 0);
    protect(image + round_page(size), hook_bytes, 5);
    if (ultrawide_bytes) protect(image + round_page(size) + hook_bytes, ultrawide_bytes, 4);
    int executable_entry = 0;
    for (uint64_t i = 0; i < ns; ++i) {
        protect(image + segments[i].address, round_page(segments[i].size), (unsigned)segments[i].flags);
        if ((segments[i].flags & 1) && entry >= segments[i].address && entry - segments[i].address < segments[i].size)
            executable_entry = 1;
    }
    if (!executable_entry) fail("entry is not executable");
    printf("Mapped %" PRIu64 " bytes, %" PRIu64 " segments; applied %" PRIu64 " relocations\n", size, ns, nr);
    dcp_startup_phase("guest image mapped");
    if (native_libc) {
        for (uint64_t m=0;m<module_count;++m) {
            int init_executable=0;
            for (uint64_t i=0;i<ns;++i)
                if ((segments[i].flags&1) && modules[m].init>=segments[i].address && modules[m].init-segments[i].address<segments[i].size) init_executable=1;
            if (!init_executable) fail("module init is not executable");
            if (modules[m].tls_module)
                runtime_set_module_tls(modules[m].tls_module,image+modules[m].tls_address,modules[m].tls_filesz,modules[m].tls_memsz);
        }
        runtime_set_main_tls(image+main_tls[0],main_tls[1],main_tls[2],main_tls[3]);
        runtime_thread_attach_main();
        runtime_set_procparam(image+procparam);
        /* Dependencies start in link order (libc first), as the PS4 dynamic linker does. */
        dcp_startup_phase("linked modules initialization");
        for (uint64_t m=0;m<module_count;++m) {
            printf("Starting linked module %" PRIu64 " at image offset 0x%" PRIx64 "; native bindings=%" PRIu64 "\n",m,modules[m].init,nb);
            typedef int (ABI *ModuleInit)(uint64_t,void *,void *);
            int result=((ModuleInit)(image+modules[m].init))(0,NULL,NULL);
            printf("Module %" PRIu64 " initializer returned %d\n",m,result);
            if (result) fail("module initializer failed");
        }
    }
    if (headless) {
        boot_trace_start("Headless boot",app0,image,size);
        headless_boot_watch(timeout_seconds);
    } else if (!check_imports && !cpu_only) startup_stall_watch(image,size);
    dcp_startup_phase("guest entry");
    dcp_startup_milestone(DCP_MILESTONE_GUEST_ENTRY);
    printf("Entering original x86-64 code at guest offset 0x%" PRIx64 "\n", entry);
    entered_game=1;
    struct { uint64_t argc; const char *argv[2]; } params = {1, {"/app0/eboot.bin", NULL}};
#ifdef _WIN32
    typedef void (ABI *Entry)(void *, void (ABI *)(void));
    ((Entry)(image + entry))(&params, guest_exit);
#else
    /* The guest main thread runs on a stack below 1 TiB like PS4 stacks. */
    enum { MAIN_STACK=8*1024*1024 };
    unsigned char *stack=runtime_low_map(MAIN_STACK,PROT_READ|PROT_WRITE);
    if (!stack) fail("cannot allocate guest main stack");
    enter_on_stack(image+entry,&params,(void *)guest_exit,stack+MAIN_STACK-64);
#endif
    fail("entry unexpectedly returned");
}
