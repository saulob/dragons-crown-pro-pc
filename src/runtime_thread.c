/* Guest threads on host pthreads. Each guest thread owns a FreeBSD-style TCB
 * (variant II: static TLS below the TCB). The loader rewrites the eboot's
 * `mov rax, fs:[0]` into `mov rax, gs:[0]`, so GS base = guest TCB while glibc
 * keeps FS. Priorities/affinity are recorded, not enforced by a PS4 scheduler.
 * Windows: GS is the TEB and cannot be moved. The guest TCB lives in a TLS slot of the TEB
 * instead, and the loader rewrites the load to `mov rax, gs:[0x1480+8*slot]` (TlsSlots),
 * the same 9-byte instruction with another displacement. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_wait.h"
#include "guest_cpu.h"
#ifdef __ANDROID__
#include "dcp_adpf.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/syscall.h>
#include <sys/mman.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <asm/prctl.h>
#endif
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define ATTR_MAGIC UINT32_C(0x41545452)
#define STACK_MARGIN (256*1024)
#define MIN_STACK (64*1024)
#define DEFAULT_STACK (1024*1024)
#define DEFAULT_PRIO 700

typedef void *(ABI *GuestEntry)(void *);
typedef struct ThreadAttr {
    uint32_t magic;
    int detached, policy, prio, inherit;
    uint64_t stack, guard, affinity;
    struct ThreadAttr *next;
} ThreadAttr;
typedef struct GuestThread {
    /* Guest-visible TCB is allocated separately; this is the ScePthread handle. */
    uint64_t *tcb;
    unsigned char *tls_block;
    pthread_t host;
    GuestEntry entry;
    void *argument, *result;
    ThreadAttr attr;
    char name[32];
    int detached, finished, joined, host_owned, exited_via_api;
    /* Written by the thread itself, read by the headless boot report. */
    const char *wait_kind;
    uint64_t wait_object, wait_since_ms, waits;
    uintptr_t wait_return;
#ifdef _WIN32
    dcp_jmp_buf exit_jump; /* no SEH unwinding through guest frames */
#else
    jmp_buf exit_jump;
    void *stack;
    size_t stack_size;
    int queued;
    struct GuestThread *next_to_reap;
#endif
    struct GuestThread *next;
} GuestThread;

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static ThreadAttr *attributes;
static GuestThread *threads;
static _Thread_local GuestThread *current;
static _Thread_local int32_t guest_errno;
static const unsigned char *tls_template;
static uint64_t tls_filesz, tls_memsz, tls_align=16;
static size_t created, joined_count, exited;
static RuntimeGuestFaultHandler fault_handler;
void runtime_thread_set_fault_handler(RuntimeGuestFaultHandler handler) { fault_handler = handler; }
void runtime_thread_counts(size_t *created_out, size_t *exited_out, size_t *active_out) {
    pthread_mutex_lock(&lock);
    if (created_out) *created_out = created;
    if (exited_out) *exited_out = exited;
    if (active_out) *active_out = created >= exited ? created - exited : 0;
    pthread_mutex_unlock(&lock);
}
size_t runtime_thread_dump_summary(char *out, size_t size) {
    if (!out || !size) return 0;
    out[0] = 0;
    pthread_mutex_lock(&lock);
    size_t used = 0, listed = 0;
    for (GuestThread *t = threads; t; t = t->next) {
        if (t->finished) continue;
        if (listed >= 24) {
            int n = snprintf(out + used, size - used, ", ...");
            if (n > 0 && (size_t)n < size - used) used += (size_t)n;
            break;
        }
        const char *tname = t->name[0] ? t->name : "guest";
        int n = snprintf(out + used, size - used, "%s%s(p=%d)", listed ? ", " : "", tname, t->attr.prio);
        if (n <= 0) break;
        used += (size_t)n >= size - used ? size - 1 - used : (size_t)n;
        ++listed;
    }
    pthread_mutex_unlock(&lock);
    return listed;
}
static int track_waits;
void runtime_thread_track_waits(int enabled) { __atomic_store_n(&track_waits,enabled,__ATOMIC_RELEASE); }
static uint64_t wait_clock_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}
void runtime_thread_wait_begin(const char *kind, uint64_t object, const void *guest_return) {
    GuestThread *t=current;
    if (!t || !__atomic_load_n(&track_waits,__ATOMIC_RELAXED)) return;
    __atomic_store_n(&t->wait_object,object,__ATOMIC_RELAXED);
    __atomic_store_n(&t->wait_return,(uintptr_t)guest_return,__ATOMIC_RELAXED);
    __atomic_store_n(&t->wait_since_ms,wait_clock_ms(),__ATOMIC_RELAXED);
    __atomic_store_n(&t->wait_kind,kind,__ATOMIC_RELEASE);
}
void runtime_thread_wait_end(void) {
    GuestThread *t=current;
    if (!t || !__atomic_load_n(&track_waits,__ATOMIC_RELAXED)) return;
    __atomic_store_n(&t->wait_kind,NULL,__ATOMIC_RELEASE);
    __atomic_store_n(&t->wait_since_ms,wait_clock_ms(),__ATOMIC_RELAXED);
    __atomic_add_fetch(&t->waits,1,__ATOMIC_RELAXED);
}
void runtime_thread_report_waits(const char *prefix, uintptr_t guest_base, uint64_t guest_size) {
    const uint64_t now=wait_clock_ms();
    pthread_mutex_lock(&lock);
    for (GuestThread *t=threads; t; t=t->next) {
        if (t->finished) continue;
        const char *kind=__atomic_load_n(&t->wait_kind,__ATOMIC_ACQUIRE);
        const uint64_t since=__atomic_load_n(&t->wait_since_ms,__ATOMIC_RELAXED);
        const uint64_t age=since && now>=since ? now-since : 0;
        const uintptr_t ret=__atomic_load_n(&t->wait_return,__ATOMIC_RELAXED);
        const uint64_t entry=guest_base && (uintptr_t)t->entry>=guest_base ? (uintptr_t)t->entry-guest_base : 0;
        char caller[48]="host";
        if (guest_base && ret>=guest_base && ret-guest_base<guest_size)
            snprintf(caller,sizeof(caller),"guest+0x%llx",(unsigned long long)(ret-guest_base));
        if (kind)
            printf("%s: thread '%s' prio=%d entry=0x%llx waiting %s object=0x%llx for %llu ms, caller %s\n",prefix,
                   t->name[0] ? t->name : "guest",t->attr.prio,(unsigned long long)entry,kind,
                   (unsigned long long)__atomic_load_n(&t->wait_object,__ATOMIC_RELAXED),(unsigned long long)age,caller);
        else
            printf("%s: thread '%s' prio=%d entry=0x%llx running, %llu waits, last ended %llu ms ago\n",prefix,
                   t->name[0] ? t->name : "guest",t->attr.prio,(unsigned long long)entry,
                   (unsigned long long)__atomic_load_n(&t->waits,__ATOMIC_RELAXED),(unsigned long long)age);
    }
    pthread_mutex_unlock(&lock);
}
/* scePthreadCancel waits on this instead of polling. winpthreads condition variables accept
 * only CLOCK_REALTIME (pthread_condattr_setclock(CLOCK_MONOTONIC) fails with EINVAL), as in runtime_sema.c. */
#ifdef _WIN32
#define WAIT_CLOCK CLOCK_REALTIME
#else
#define WAIT_CLOCK CLOCK_MONOTONIC
#endif
static pthread_cond_t finished_cond;
static pthread_once_t finished_cond_once=PTHREAD_ONCE_INIT;
static void finished_cond_init(void) {
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr,WAIT_CLOCK);
    pthread_cond_init(&finished_cond,&attr);
    pthread_condattr_destroy(&attr);
}
#ifndef _WIN32
/* Detached threads whose stacks can be reused once they have exited; the host threads stay joinable for that. */
static GuestThread *to_reap;
static void queue_for_reap_locked(GuestThread *t) {
    if (!t->detached || !t->finished || t->queued) return;
    t->queued=1; t->next_to_reap=to_reap; to_reap=t;
}
static void release_stack(GuestThread *t) {
    runtime_stack_release(t->stack,t->stack_size);
    t->stack=NULL;
}
static void reap_detached(void) {
    pthread_mutex_lock(&lock);
    GuestThread *list=to_reap;
    to_reap=NULL;
    pthread_mutex_unlock(&lock);
    for (GuestThread *t=list,*next;t;t=next) {
        next=t->next_to_reap;
        pthread_join(t->host,NULL);
        release_stack(t);
    }
}
#endif

void runtime_set_main_tls(const void *data,uint64_t filesz,uint64_t memsz,uint64_t align) {
    tls_template=data; tls_filesz=filesz; tls_memsz=memsz; tls_align=align ? align : 16;
}
static uint64_t tls_offset(void) { return (tls_memsz+tls_align-1)&~(tls_align-1); }
#ifdef _WIN32
/* TEB TlsSlots[64] start at gs:0x1480; slots 64+ live elsewhere and cannot be used. */
static DWORD tls_slot=TLS_OUT_OF_INDEXES;
uint32_t runtime_thread_tcb_offset(void) {
    if (tls_slot==TLS_OUT_OF_INDEXES) {
        tls_slot=TlsAlloc();
        if (tls_slot>=64) { fprintf(stderr,"STOP: no TEB TLS slot below 64 (got %lu)\n",tls_slot); exit(21); }
    }
    return 0x1480+8*(uint32_t)tls_slot;
}
static void set_gs(void *base) {
    runtime_thread_tcb_offset();
    if (!TlsSetValue(tls_slot,base)) { fprintf(stderr,"STOP: TlsSetValue failed (%lu)\n",GetLastError()); exit(21); }
}
#define tls_block_alloc(size) _aligned_malloc(size,64)
#elif defined(__x86_64__) || defined(_M_X64)
static void set_gs(void *base) {
    if (syscall(SYS_arch_prctl,ARCH_SET_GS,(unsigned long)base)) { perror("STOP: arch_prctl(ARCH_SET_GS)"); exit(21); }
}
static void *tls_block_alloc(size_t size) {
    void *p = NULL;
    return posix_memalign(&p, 64, size) == 0 ? p : NULL;
}
#else
static void set_gs(void *base) { guest_set_gs_base((uint64_t)(uintptr_t)base); }
static void *tls_block_alloc(size_t size) {
    void *p = NULL;
    return posix_memalign(&p, 64, size) == 0 ? p : NULL;
}
#endif
/* Build TCB/static TLS for the calling host thread and point GS at it. */
static void attach(GuestThread *t) {
    uint64_t offset=tls_offset();
    size_t total=offset+256;
    unsigned char *block=tls_block_alloc((total+63)&~(size_t)63);
    if (!block) { fputs("Cannot allocate guest TLS\n",stderr); exit(1); }
    memset(block,0,total);
    if (tls_filesz) memcpy(block,tls_template,tls_filesz);
    uint64_t *tcb=(uint64_t *)(block+offset);
    static uint64_t dtv[3];
    tcb[0]=(uint64_t)(uintptr_t)tcb;         /* tcb_self */
    tcb[1]=(uint64_t)(uintptr_t)dtv;         /* tcb_dtv (static module only) */
    tcb[2]=(uint64_t)(uintptr_t)t;           /* tcb_thread */
    t->tls_block=block; t->tcb=tcb;
    set_gs(tcb);
    current=t;
}
static GuestThread *new_thread(void) {
    GuestThread *t=calloc(1,sizeof(*t));
    if (!t) return NULL;
    t->attr=(ThreadAttr){.magic=ATTR_MAGIC,.policy=1,.prio=DEFAULT_PRIO,.stack=DEFAULT_STACK,.affinity=0x7f};
    return t;
}
static void publish(GuestThread *t) {
    pthread_mutex_lock(&lock); t->next=threads; threads=t; pthread_mutex_unlock(&lock);
}
/* Host threads that call into guest code without being created by the guest
 * (the main thread, test threads) get a record on first use. */
GuestThread *runtime_thread_current(void) {
    if (current) return current;
    GuestThread *t=new_thread();
    if (!t) { fputs("Cannot allocate guest thread\n",stderr); exit(1); }
    t->host=pthread_self(); t->host_owned=1;
    snprintf(t->name,sizeof(t->name),"host");
    attach(t); publish(t);
    return t;
}
/* Host threads that call guest code (HLE decoders invoking guest callbacks) need
 * a TCB/TLS like guest threads; the record lives until process exit. */
void runtime_thread_attach_host(const char *name) {
    GuestThread *t=runtime_thread_current();
    snprintf(t->name,sizeof(t->name),"%s",name ? name : "host");
}
void runtime_thread_attach_main(void) {
    GuestThread *t=runtime_thread_current();
    snprintf(t->name,sizeof(t->name),"main");
}
static GuestThread *find_thread(void *handle) {
    GuestThread *found=NULL;
    pthread_mutex_lock(&lock);
    for (GuestThread *t=threads;t;t=t->next) if (t==handle) { found=t; break; }
    pthread_mutex_unlock(&lock);
    return found;
}
static ThreadAttr *find_attr(ThreadAttr **slot) {
    if (!slot || !*slot) return NULL;
    ThreadAttr *found=NULL;
    pthread_mutex_lock(&lock);
    for (ThreadAttr *a=attributes;a;a=a->next) if (a==*slot && a->magic==ATTR_MAGIC) { found=a; break; }
    pthread_mutex_unlock(&lock);
    return found;
}

static ABI void *thread_self(void) { return runtime_thread_current(); }
const char *runtime_thread_name(void *handle) {
    if (!handle) return current ? current->name : NULL;
    GuestThread *t=find_thread(handle);
    return t ? t->name : NULL;
}
static ABI int32_t *guest_error(void) { return &guest_errno; }
int32_t *runtime_errno(void) { return &guest_errno; }

static ABI int32_t attr_init(ThreadAttr **out) {
    if (!out) return ERR(22);
    ThreadAttr *a=calloc(1,sizeof(*a));
    if (!a) return ERR(12);
    *a=(ThreadAttr){.magic=ATTR_MAGIC,.policy=1,.prio=DEFAULT_PRIO,.inherit=4,.stack=DEFAULT_STACK,.guard=4096,.affinity=0x7f};
    pthread_mutex_lock(&lock); a->next=attributes; attributes=a; pthread_mutex_unlock(&lock);
    *out=a; return 0;
}
static ABI int32_t attr_destroy(ThreadAttr **slot) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    pthread_mutex_lock(&lock);
    ThreadAttr **link=&attributes;
    while (*link!=a) link=&(*link)->next;
    *link=a->next; a->magic=0;
    pthread_mutex_unlock(&lock);
    free(a); *slot=NULL; return 0;
}
static ABI int32_t attr_get(void *thread,ThreadAttr **out) {
    ThreadAttr *a=find_attr(out);
    if (!a || !thread) return ERR(22);
    GuestThread *t=find_thread(thread);
    if (!t) return ERR(3);
    ThreadAttr *next=a->next;
    *a=t->attr; a->magic=ATTR_MAGIC; a->next=next;
    a->detached=t->detached;
    return 0;
}
static ABI int32_t attr_set_stack(ThreadAttr **slot,uint64_t size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || size<16384) return ERR(22);
    a->stack=size; return 0;
}
static ABI int32_t attr_get_stack(ThreadAttr **slot,uint64_t *size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !size) return ERR(22);
    *size=a->stack; return 0;
}
/* scePthreadAttrGetstack: the host allocates guest stacks, so the address is the calling
 * thread's own stack base (callers query the attributes of the thread they run on). */
static ABI int32_t attr_get_stack_full(ThreadAttr **slot,void **address,uint64_t *size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !address || !size) return ERR(22);
#ifdef _WIN32
    ULONG_PTR low=0,high=0;
    GetCurrentThreadStackLimits(&low,&high);
    *address=(void *)low;
#else
    *address=(current && current->stack) ? current->stack : NULL;
#endif
    *size=a->stack; return 0;
}
static ABI int32_t attr_set_detach(ThreadAttr **slot,int state) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (state!=0 && state!=1)) return ERR(22);
    a->detached=state; return 0;
}
static ABI int32_t attr_get_detach(ThreadAttr **slot,int *state) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !state) return ERR(22);
    *state=a->detached; return 0;
}
static ABI int32_t attr_set_policy(ThreadAttr **slot,int policy) {
    ThreadAttr *a=find_attr(slot);
    if (!a || policy<1 || policy>3) return ERR(22);
    a->policy=policy; return 0;
}
static ABI int32_t attr_set_inherit(ThreadAttr **slot,int inherit) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (inherit!=0 && inherit!=4)) return ERR(22);
    a->inherit=inherit; return 0;
}
static ABI int32_t attr_set_param(ThreadAttr **slot,const int *param) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !param) return ERR(22);
    a->prio=*param; return 0;
}
static ABI int32_t attr_get_param(ThreadAttr **slot,int *param) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !param) return ERR(22);
    *param=a->prio; return 0;
}
static ABI int32_t attr_set_affinity(ThreadAttr **slot,uint64_t mask) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    a->affinity=mask; return 0;
}
static ABI int32_t attr_affinity(ThreadAttr **slot,uint64_t *mask) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !mask) return ERR(22);
    *mask=a->affinity; return 0;
}
static ABI int32_t attr_set_guard(ThreadAttr **slot,uint64_t size) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    a->guard=size; return 0;
}

/* Linux thread names hold 15 characters; longer ones would be rejected. */
static void set_host_name(const char *name) {
    char host[16]={0};
    memcpy(host,name,strnlen(name,sizeof(host)-1));
    pthread_setname_np(pthread_self(),host);
#ifdef __ANDROID__
    dcp_adpf_guest_thread_named(name);
#endif
}
#ifdef _WIN32
#define exit_setjmp(t) dcp_setjmp((t)->exit_jump)
#define exit_longjmp(t) dcp_longjmp((t)->exit_jump,1)
#else
#define exit_setjmp(t) setjmp((t)->exit_jump)
#define exit_longjmp(t) longjmp((t)->exit_jump,1)
#endif
static void *host_start(void *p) {
    GuestThread *t=p;
    attach(t);
    set_host_name(t->name);
    if (guest_cpu_backend() != GUEST_CPU_NATIVE) {
        uint64_t arg = (uint64_t)(uintptr_t)t->argument;
#ifndef _WIN32
        void *guest_top = t->stack ? (char *)t->stack + t->stack_size : NULL;
#else
        void *guest_top = NULL;
#endif
        uint64_t ret = guest_top ? guest_call_on_stack((uintptr_t)t->entry, &arg, 1, guest_top)
                                 : guest_call((uintptr_t)t->entry, &arg, 1);
        GuestFault fault;
        GuestContext ctx;
        if (guest_cpu_take_fault_context(&fault, &ctx) && fault_handler) {
            fault_handler(t->name, fault.trap, fault.error, fault.rip, ctx.gpr[GUEST_RSP], ctx.gpr[GUEST_RBP],
                          ctx.gpr[GUEST_RAX], ctx.gpr[GUEST_RDI]);
        }
        if (!t->exited_via_api) t->result = (void *)(uintptr_t)ret;
        runtime_thread_keys_cleanup();
        guest_cpu_thread_exit();
    } else {
        if (!exit_setjmp(t)) t->result=t->entry(t->argument);
        runtime_thread_keys_cleanup();
    }
#ifdef __ANDROID__
    dcp_adpf_unregister_current_thread();
#endif
    pthread_once(&finished_cond_once,finished_cond_init);
    pthread_mutex_lock(&lock); t->finished=1; ++exited;
#ifndef _WIN32
    queue_for_reap_locked(t);
#endif
    pthread_cond_broadcast(&finished_cond);
    pthread_mutex_unlock(&lock);
    return t->result;
}
static int32_t create(GuestThread **out,ThreadAttr **attr_slot,GuestEntry entry,void *argument,const char *name) {
    if (!out || !entry) return ERR(22);
    ThreadAttr *a=NULL;
    if (attr_slot && !(a=find_attr(attr_slot))) return ERR(22);
    GuestThread *t=new_thread();
    if (!t) return ERR(12);
    if (a) { t->attr=*a; t->attr.next=NULL; }
    t->entry=entry; t->argument=argument; t->detached=t->attr.detached;
    snprintf(t->name,sizeof(t->name),"%s",name ? name : "guest");
    pthread_attr_t host;
    pthread_attr_init(&host);
    uint64_t stack=t->attr.stack<MIN_STACK ? MIN_STACK : t->attr.stack;
    /* Stacks below 1 TiB as on PS4; guest code may pack stack addresses. */
    size_t stack_bytes=(size_t)stack+STACK_MARGIN;
#ifdef _WIN32
    /* Windows places the stack itself (low: no high-entropy ASLR) and commits all of it:
     * guest code has no stack probes and would step over the guard page. */
    pthread_attr_setstacksize(&host,stack_bytes);
#else
    reap_detached();
    stack_bytes=(stack_bytes+16383)&~(size_t)16383;
    t->stack=runtime_stack_acquire(stack_bytes);
    if (guest_cpu_backend() != GUEST_CPU_NATIVE) {
        /* Emulated guest code runs on t->stack; the host pthread keeps its own stack for FEX JIT and HLE calls. */
        t->stack_size=t->stack ? stack_bytes : 0;
        pthread_attr_setstacksize(&host,4u << 20);
    } else if (t->stack) { t->stack_size=stack_bytes; pthread_attr_setstack(&host,t->stack,stack_bytes); }
    else pthread_attr_setstacksize(&host,stack_bytes);
#endif
    publish(t);
    /* Publish the handle before the thread can run and inspect itself. */
    *out=t;
    int e=pthread_create(&t->host,&host,host_start,t);
    pthread_attr_destroy(&host);
    if (e) { fprintf(stderr,"STOP: host pthread_create failed: %d\n",e); exit(21); }
#ifdef _WIN32
    if (t->detached) pthread_detach(t->host);
#endif
    pthread_mutex_lock(&lock); ++created; pthread_mutex_unlock(&lock);
    printf("Runtime: guest thread '%s' created (stack=%llu, prio=%d)\n",t->name,(unsigned long long)stack,t->attr.prio);
    return 0;
}
static ABI int32_t thread_create(GuestThread **out,ThreadAttr **attr,GuestEntry entry,void *argument,const char *name) {
    return create(out,attr,entry,argument,name);
}
static ABI int32_t thread_join(GuestThread *t,void **result) {
    if (!find_thread(t) || t->host_owned) return ERR(3);
    if (t==current) return ERR(11);
    if (t->detached || t->joined) return ERR(22);
#ifdef __ANDROID__
    /* bionic has no timed join: wait for the finish flag first, so a stopped boot is not held here. */
    pthread_once(&finished_cond_once,finished_cond_init);
    pthread_mutex_lock(&lock);
    while (!t->finished)
        if (dcp_cond_wait(&finished_cond,&lock,NULL,WAIT_CLOCK,DCP_CANCELLED)==ECANCELED) {
            pthread_mutex_unlock(&lock);
            return ERR(85);
        }
    pthread_mutex_unlock(&lock);
#endif
    t->joined=1;
    void *value=NULL;
    runtime_thread_wait_begin("thread join",(uint64_t)(uintptr_t)t,__builtin_return_address(0));
    int e=pthread_join(t->host,&value);
    runtime_thread_wait_end();
    if (e) { fprintf(stderr,"STOP: host pthread_join failed: %d\n",e); exit(21); }
    if (result) *result=t->result;
#ifndef _WIN32
    if (t->stack) release_stack(t);
#endif
    pthread_mutex_lock(&lock); ++joined_count; pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t thread_detach(GuestThread *t) {
    if (!find_thread(t)) return ERR(3);
    if (t->detached) return ERR(22);
#ifdef _WIN32
    t->detached=1;
    if (!t->host_owned) pthread_detach(t->host);
#else
    /* A joined host thread must not reach the reaper, which joins it again. */
    if (t->joined) return ERR(22);
    pthread_mutex_lock(&lock);
    t->detached=1;
    queue_for_reap_locked(t);
    pthread_mutex_unlock(&lock);
#endif
    return 0;
}
/* No cancellation points are implemented: a host-side async cancel could unwind through guest frames with no
 * registered unwind info. The game's ally-loading thread is detached, so its join cannot wait for it; cancel must,
 * or the Inn frees the object while the worker is still using it. */
static ABI int32_t thread_cancel(GuestThread *t) {
    if (!find_thread(t)) return ERR(3);
    if (t==current) return ERR(11);
    pthread_once(&finished_cond_once,finished_cond_init);
    pthread_mutex_lock(&lock);
    if (t->finished) { pthread_mutex_unlock(&lock); return ERR(3); }
    while (!t->finished)
        if (dcp_cond_wait(&finished_cond,&lock,NULL,WAIT_CLOCK,DCP_CANCELLED)==ECANCELED) break;
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI void thread_exit(void *value) {
    GuestThread *t=runtime_thread_current();
    if (t->host_owned) { fputs("STOP: pthread_exit on host-owned/main thread\n",stderr); exit(21); }
    t->result=value;
    t->exited_via_api=1;
    if (guest_cpu_backend() != GUEST_CPU_NATIVE && guest_cpu_return_now((uint64_t)(uintptr_t)value)) return;
    /* No host unwinder: guest frames have no registered FDEs. */
    exit_longjmp(t);
}
static ABI int32_t thread_yield(void) { sched_yield(); return 0; }
static ABI int32_t thread_get_prio(GuestThread *t,int *prio) {
    if (!find_thread(t)) return ERR(3);
    if (!prio) return ERR(22);
    *prio=t->attr.prio; return 0;
}
static ABI int32_t thread_set_prio(GuestThread *t,int prio) {
    if (!find_thread(t)) return ERR(3);
    t->attr.prio=prio; return 0;
}
static ABI int32_t thread_set_affinity(GuestThread *t,uint64_t mask) {
    if (!find_thread(t)) return ERR(3);
    t->attr.affinity=mask; return 0;
}
static ABI int32_t thread_get_affinity(GuestThread *t,uint64_t *mask) {
    if (!find_thread(t)) return ERR(3);
    if (!mask) return ERR(22);
    *mask=t->attr.affinity; return 0;
}
static ABI int32_t thread_rename(GuestThread *t,const char *name) {
    if (!find_thread(t)) return ERR(3);
    if (!name) return ERR(22);
    snprintf(t->name,sizeof(t->name),"%s",name);
    if (t==current) set_host_name(t->name);
    return 0;
}
static ABI int32_t thread_get_name(GuestThread *t,char *name) {
    if (!find_thread(t)) return ERR(3);
    if (!name) return ERR(22);
    snprintf(name,sizeof(t->name),"%s",t->name);
    return 0;
}
static ABI int32_t thread_equal(GuestThread *a,GuestThread *b) { return a==b; }

/* POSIX (libScePosix) variants return positive errno values. */
static int32_t posix(int32_t r) { return r ? (int32_t)((uint32_t)r&0xffff) : 0; }
static ABI int32_t posix_attr_init(ThreadAttr **a) { return posix(attr_init(a)); }
static ABI int32_t posix_attr_destroy(ThreadAttr **a) { return posix(attr_destroy(a)); }
static ABI int32_t posix_attr_set_detach(ThreadAttr **a,int s) { return posix(attr_set_detach(a,s)); }
static ABI int32_t posix_attr_set_stack(ThreadAttr **a,uint64_t s) { return posix(attr_set_stack(a,s)); }
static ABI int32_t posix_attr_set_param(ThreadAttr **a,const int *p) { return posix(attr_set_param(a,p)); }
static ABI int32_t posix_create(GuestThread **t,ThreadAttr **a,GuestEntry e,void *arg) { return posix(create(t,a,e,arg,"posix")); }
static ABI int32_t posix_create_name(GuestThread **t,ThreadAttr **a,GuestEntry e,void *arg,const char *name) { return posix(create(t,a,e,arg,name)); }
static ABI int32_t posix_join(GuestThread *t,void **r) { return posix(thread_join(t,r)); }

uintptr_t runtime_thread_resolve(const char *name) {
    static const struct { const char *nid; void *fn; } table[]={
        {"aI+OeCz8xrQ#libkernel",thread_self}, {"EotR8a3ASf4#libkernel",thread_self},
        {"9BcDykPmo1I#libkernel",guest_error},
        {"nsYoNRywwNg#libkernel",attr_init}, {"62KCwEMmzcM#libkernel",attr_destroy},
        {"x1X76arYMxU#libkernel",attr_get}, {"8+s5BzZjxSg#libkernel",attr_affinity},
        {"UTXzJbWhhTE#libkernel",attr_set_stack}, {"-Wreprtu0Qs#libkernel",attr_set_detach},
        {"4+h9EzwKF4I#libkernel",attr_set_policy}, {"DzES9hQF4f4#libkernel",attr_set_param},
        {"3qxgM4ezETA#libkernel",attr_set_affinity}, {"eXbUSpEaTsA#libkernel",attr_set_inherit},
        {"JaRMy+QcpeU#libkernel",attr_get_detach}, {"-fA+7ZlGDQs#libkernel",attr_get_stack},
        {"-quPa4SEJUw#libkernel",attr_get_stack_full},
        {"FXPWHNk8Of0#libkernel",attr_get_param}, {"El+cQ20DynU#libkernel",attr_set_guard},
        {"6UgtwV+0zb4#libkernel",thread_create}, {"onNY9Byn-W8#libkernel",thread_join},
        {"4qGrR6eoP9Y#libkernel",thread_detach}, {"qBDmpCyGssE#libkernel",thread_cancel}, {"3kg7rT0NQIs#libkernel",thread_exit},
        {"T72hz6ffq08#libkernel",thread_yield}, {"1tKyG7RlMJo#libkernel",thread_get_prio},
        {"W0Hpm2X0uPE#libkernel",thread_set_prio}, {"bt3CTBKmGyI#libkernel",thread_set_affinity}, {"rcrVFJsQWRY#libkernel",thread_get_affinity},
        {"GBUY7ywdULE#libkernel",thread_rename}, {"How7B8Oet6k#libkernel",thread_get_name}, {"3PtV6p3QNX4#libkernel",thread_equal},
        {"wtkt-teR1so#libkernel",posix_attr_init}, {"zHchY8ft5pk#libkernel",posix_attr_destroy},
        {"E+tyo3lp5Lw#libkernel",posix_attr_set_detach}, {"2Q0z6rnBrTE#libkernel",posix_attr_set_stack},
        {"euKRgm0Vn2M#libkernel",posix_attr_set_param}, {"OxhIB8LB-PQ#libkernel",posix_create},
        {"Jmi+9w9u0E4#libkernel",posix_create_name}, {"h9CcP3J0oVM#libkernel",posix_join},
        {"FJrT5LuUBAU#libkernel",thread_exit},
    };
    for (size_t i=0;i<sizeof(table)/sizeof(*table);++i)
        if (!strcmp(name,table[i].nid)) return (uintptr_t)table[i].fn;
    return 0;
}
void runtime_thread_report(void) {
    pthread_mutex_lock(&lock);
    printf("Runtime: guest threads created=%zu, exited=%zu, joined=%zu\n",created,exited,joined_count);
    pthread_mutex_unlock(&lock);
}
