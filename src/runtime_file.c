/* Guest file system: PS4 mount points mapped onto host directories.
 *   /app0, /hostapp  -> game package root (read-only by convention)
 *   /temp0, /download0, /data, and mounts added by SaveData -> user directory
 * Guest descriptors are small integers in our own table; stdio 0-2 pass through.
 * Paths containing ".." components are rejected rather than normalized. */
#define _GNU_SOURCE
#include "runtime.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
/* 64-bit sizes and times; directories are never opened as CRT descriptors. */
typedef struct _stat64 HostStat;
#define host_stat(path,s) _stat64(path,s)
#define host_fstat(fd,s) _fstat64(fd,s)
#define host_lseek _lseeki64
#define O_DIRECTORY 0x40000000 /* dcp marker, removed before _open */
#else
typedef struct stat HostStat;
#define host_stat(path,s) stat(path,s)
#define host_fstat(fd,s) fstat(fd,s)
#define host_lseek lseek
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define MAX_FILES 1024
#define MAX_MOUNTS 16

typedef struct { int64_t sec, nsec; } GuestTimespec;
typedef struct {
    uint32_t dev, ino;
    uint16_t mode, nlink;
    uint32_t uid, gid, rdev;
    GuestTimespec atime, mtime, ctime;
    int64_t size, blocks;
    uint32_t blksize, flags, gen;
    int32_t lspare;
    GuestTimespec birthtime;
} GuestStat;
_Static_assert(sizeof(GuestStat)==120,"FreeBSD stat layout");

typedef struct { char *names; size_t count, *offsets; unsigned char *types; } Listing;
/* A game file the guest reads with byte ranges replaced and possibly past its end; the host file is never written. */
typedef struct { uint64_t offset, size; const unsigned char *data; } OverlayPatch;
typedef struct { char guest[512]; uint64_t length; OverlayPatch *patches; size_t count; } Overlay;
/* save: open for writing inside a read-write save mount. */
typedef struct { int used, host, save; Listing *dir; size_t position; char path[512]; const Overlay *overlay; } File;
typedef struct { char guest[64]; char host[512]; } Mount;
#define MAX_OVERLAYS 4
static File files[MAX_FILES];
static Mount mounts[MAX_MOUNTS];
static Overlay overlays[MAX_OVERLAYS];
static size_t overlay_count;
static size_t mount_count, opens, reads, writes, missing;
static uint64_t bytes_read;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int save_writes;
int runtime_file_save_writes(void) { return __atomic_load_n(&save_writes,__ATOMIC_ACQUIRE); }
void runtime_file_sync_saves(void) {
    pthread_mutex_lock(&lock);
    for (int i=0;i<MAX_FILES;++i)
        if (files[i].used && files[i].save && files[i].host>=0 && fsync(files[i].host))
            printf("Runtime: save file %s could not be synced (errno=%d)\n",files[i].path,errno);
    pthread_mutex_unlock(&lock);
}

int runtime_file_mount(const char *guest,const char *host) {
    pthread_mutex_lock(&lock);
    for (size_t i=0;i<mount_count;++i) if (!strcmp(mounts[i].guest,guest)) {
        snprintf(mounts[i].host,sizeof(mounts[i].host),"%s",host);
        pthread_mutex_unlock(&lock); return 0;
    }
    if (mount_count==MAX_MOUNTS || strlen(guest)>=64 || strlen(host)>=512) { pthread_mutex_unlock(&lock); return -1; }
    snprintf(mounts[mount_count].guest,64,"%s",guest);
    snprintf(mounts[mount_count].host,512,"%s",host);
    ++mount_count;
    pthread_mutex_unlock(&lock);
    return 0;
}
void runtime_file_unmount(const char *guest) {
    pthread_mutex_lock(&lock);
    for (size_t i=0;i<mount_count;++i) if (!strcmp(mounts[i].guest,guest)) {
        mounts[i]=mounts[--mount_count]; break;
    }
    pthread_mutex_unlock(&lock);
}
static char user_root[512]="user";
const char *runtime_file_user_dir(void) { return user_root; }
void runtime_file_configure(const char *app0,const char *user) {
    char path[600];
    snprintf(user_root,sizeof(user_root),"%s",user);
    runtime_file_mount("/app0",app0);
    runtime_file_mount("/hostapp",app0);
    const char *writable[]={"temp0","download0","data"};
    mkdir(user,0755);
    for (int i=0;i<3;++i) {
        snprintf(path,sizeof(path),"%s/%s",user,writable[i]);
        mkdir(path,0755);
        char guest[32]; snprintf(guest,sizeof(guest),"/%s",writable[i]);
        runtime_file_mount(guest,path);
    }
}
#ifndef _WIN32
/* The PS4 file system ignores case, Linux's does not: a path component that does not exist is replaced by the
 * entry of its folder that differs only in case. The mount's own folder (the first `root` bytes) is exact. */
static void match_case(char *path,size_t root) {
    if (root && path[root-1]=='/') --root;
    for (size_t at=root;path[at]=='/';) {
        size_t start=at+1,end=start;
        while (path[end] && path[end]!='/') ++end;
        if (end==start) { at=end; continue; }
        char saved=path[end];
        path[end]=0;
        struct stat info;
        if (lstat(path,&info)) {
            path[at]=0;
            DIR *folder=opendir(path);
            path[at]='/';
            int found=0;
            for (struct dirent *e; folder && !found && (e=readdir(folder));)
                if (strlen(e->d_name)==end-start && !strcasecmp(e->d_name,path+start)) { memcpy(path+start,e->d_name,end-start); found=1; }
            if (folder) closedir(folder);
            if (!found) { path[end]=saved; return; }
        }
        path[end]=saved;
        at=end;
    }
}
#endif
static void absolute_guest_path(const char *guest,char *out,size_t size) {
    if (guest[0]!='/') snprintf(out,size,"/app0/%s",guest);
    else snprintf(out,size,"%s",guest);
}
static int same_path_ignoring_case(const char *a,const char *b) {
    for (;*a && *b;++a,++b) if (tolower((unsigned char)*a)!=tolower((unsigned char)*b)) return 0;
    return *a==*b;
}
static const Overlay *overlay_of(const char *guest) {
    if (!guest || !*guest || !overlay_count) return NULL;
    char path[1024];
    absolute_guest_path(guest,path,sizeof(path));
    for (size_t i=0;i<overlay_count;++i) if (same_path_ignoring_case(overlays[i].guest,path)) return &overlays[i];
    return NULL;
}
/* Registered before the guest starts: opens and reads take no lock for the table. The patches' data is borrowed, not
 * copied, and must stay valid for the life of the process. */
int runtime_file_overlay(const char *guest,uint64_t length,const RuntimeFilePatch *patches,size_t count) {
    if (!guest || overlay_count==MAX_OVERLAYS || overlay_of(guest) || strlen(guest)+6>=sizeof(overlays[0].guest)) return -1;
    for (size_t i=0;i<count;++i)
        if (patches[i].offset>length || patches[i].size>length-patches[i].offset) return -1;
    Overlay o={.length=length,.patches=calloc(count ? count : 1,sizeof(OverlayPatch))};
    if (!o.patches) return -1;
    for (;o.count<count;++o.count) {
        const RuntimeFilePatch *p=&patches[o.count];
        o.patches[o.count]=(OverlayPatch){p->offset,p->size,p->data};
    }
    absolute_guest_path(guest,o.guest,sizeof(o.guest));
    overlays[overlay_count++]=o;
    return 0;
}
size_t runtime_file_overlay_describe(const char *guest,uint64_t *length,RuntimeFilePatch *out,size_t capacity) {
    const Overlay *o=overlay_of(guest);
    if (length) *length=o ? o->length : 0;
    if (!o) return 0;
    for (size_t i=0;out && i<o->count && i<capacity;++i) out[i]=(RuntimeFilePatch){o->patches[i].offset,o->patches[i].size,o->patches[i].data};
    return o->count;
}
int runtime_file_overlay_extend(const char *guest,uint64_t length,const RuntimeFilePatch *patches,size_t count) {
    Overlay *o=(Overlay *)overlay_of(guest);
    if (!o || length<o->length || (count && !patches)) return -1;
    for (size_t i=0;i<count;++i)
        if (patches[i].offset>length || patches[i].size>length-patches[i].offset) return -1;
    OverlayPatch *grown=calloc(o->count+count ? o->count+count : 1,sizeof(OverlayPatch));
    if (!grown) return -1;
    if (o->count) memcpy(grown,o->patches,o->count*sizeof(OverlayPatch));
    for (size_t i=0;i<count;++i) grown[o->count+i]=(OverlayPatch){patches[i].offset,patches[i].size,patches[i].data};
    free(o->patches);
    o->patches=grown;
    o->count+=count;
    o->length=length;
    return 0;
}
int runtime_file_overlay_replace(const char *guest,uint64_t offset,uint64_t size,const void *data) {
    const Overlay *o=overlay_of(guest);
    if (!o || !data) return -1;
    for (size_t i=0;i<o->count;++i) {
        OverlayPatch *p=&o->patches[i];
        if (p->offset==offset && p->size==size) { __atomic_store_n(&p->data,(const unsigned char *)data,__ATOMIC_RELEASE); return 0; }
    }
    return -1;
}
/* Resolve a guest path to a host path; returns 0 or a host errno. */
static int translate(const char *guest,char *out,size_t size) {
    if (!guest || !*guest) return ENOENT;
    char buffer[1024];
    absolute_guest_path(guest,buffer,sizeof(buffer));
    for (const char *p=buffer;(p=strstr(p,".."));p+=2)
        if ((p==buffer || p[-1]=='/') && (p[2]==0 || p[2]=='/')) return EACCES;
    pthread_mutex_lock(&lock);
    size_t best=0; const Mount *m=NULL;
    for (size_t i=0;i<mount_count;++i) {
        size_t n=strlen(mounts[i].guest);
        if (!strncmp(buffer,mounts[i].guest,n) && (buffer[n]=='/' || !buffer[n]) && n>best) { best=n; m=&mounts[i]; }
    }
    int result=0;
    size_t root=0;
    if (!m) result=ENOENT;
    else if ((size_t)snprintf(out,size,"%s%s",m->host,buffer+best)>=size) result=ENAMETOOLONG;
    else root=strlen(m->host);
    pthread_mutex_unlock(&lock);
    if (result==ENOENT) fprintf(stderr,"Runtime: no mount for guest path %s\n",guest);
#ifndef _WIN32
    if (!result) match_case(out,root);
#else
    (void)root;
#endif
    return result;
}
static int host_flags(int flags) {
    int r;
    switch (flags&3) { case 0: r=O_RDONLY; break; case 1: r=O_WRONLY; break; default: r=O_RDWR; }
    if (flags&0x4) r|=O_NONBLOCK;
    if (flags&0x8) r|=O_APPEND;
    if (flags&0x80) r|=O_SYNC;
    if (flags&0x200) r|=O_CREAT;
    if (flags&0x400) r|=O_TRUNC;
    if (flags&0x800) r|=O_EXCL;
    if (flags&0x20000) r|=O_DIRECTORY;
#ifdef _WIN32
    r|=O_BINARY;
#endif
    return r|O_CLOEXEC;
}
static void free_listing(Listing *l) { if (l) { free(l->names); free(l->offsets); free(l->types); free(l); } }
static Listing *list_directory(const char *path) {
    DIR *d=opendir(path);
    if (!d) return NULL;
    Listing *l=calloc(1,sizeof(*l));
    size_t capacity=0,bytes=0,cap_names=0;
    struct dirent *e;
    while (l && (e=readdir(d))) {
        size_t n=strlen(e->d_name)+1;
        if (l->count==capacity) {
            capacity=capacity ? capacity*2 : 64;
            l->offsets=realloc(l->offsets,capacity*sizeof(size_t));
            l->types=realloc(l->types,capacity);
        }
        if (bytes+n>cap_names) { cap_names=(bytes+n)*2; l->names=realloc(l->names,cap_names); }
        if (!l->offsets || !l->types || !l->names) { fputs("Out of memory listing directory\n",stderr); exit(1); }
        memcpy(l->names+bytes,e->d_name,n);
        l->offsets[l->count]=bytes;
#ifdef _WIN32
        /* MinGW's dirent has no d_type. */
        char child[1100]; HostStat entry;
        snprintf(child,sizeof(child),"%s/%s",path,e->d_name);
        l->types[l->count]=host_stat(child,&entry) ? 0 : S_ISDIR(entry.st_mode) ? 4 : S_ISREG(entry.st_mode) ? 8 : 0;
#else
        unsigned char type=e->d_type;
        if (type==DT_LNK || type==DT_UNKNOWN) {
            struct stat entry;
            if (!fstatat(dirfd(d),e->d_name,&entry,0))
                type=S_ISDIR(entry.st_mode) ? DT_DIR : S_ISREG(entry.st_mode) ? DT_REG : type;
        }
        l->types[l->count]=type==DT_DIR ? 4 : type==DT_REG ? 8 : type==DT_LNK ? 10 : 0;
#endif
        ++l->count; bytes+=n;
    }
    closedir(d);
    return l;
}
static void convert_stat(const HostStat *s,GuestStat *g) {
    memset(g,0,sizeof(*g));
    g->dev=(uint32_t)s->st_dev; g->ino=(uint32_t)s->st_ino;
    g->nlink=(uint16_t)s->st_nlink;
    g->size=s->st_size;
#ifdef _WIN32
    /* FreeBSD mode bits: directories rwxr-xr-x, files rw-r--r--. */
    g->mode=(uint16_t)(S_ISDIR(s->st_mode) ? 0040755 : 0100644);
    g->blocks=(s->st_size+511)/512; g->blksize=4096;
    g->atime=(GuestTimespec){s->st_atime,0};
    g->mtime=(GuestTimespec){s->st_mtime,0};
    g->ctime=(GuestTimespec){s->st_ctime,0};
#else
    g->mode=(uint16_t)s->st_mode;
    g->blocks=s->st_blocks; g->blksize=(uint32_t)s->st_blksize;
    g->atime=(GuestTimespec){s->st_atim.tv_sec,s->st_atim.tv_nsec};
    g->mtime=(GuestTimespec){s->st_mtim.tv_sec,s->st_mtim.tv_nsec};
    g->ctime=(GuestTimespec){s->st_ctim.tv_sec,s->st_ctim.tv_nsec};
#endif
    g->birthtime=g->ctime;
}
static File *get(int fd) {
    if (fd<3 || fd>=MAX_FILES || !files[fd].used) return NULL;
    return &files[fd];
}
/* Game mounts are read-only. Saves use other mounts. */
static int game_path(const char *p) {
    if (!p || !*p) return 0;
    if (*p!='/') return 1;
    return (!strncmp(p,"/app0",5) && (!p[5] || p[5]=='/')) ||
           (!strncmp(p,"/hostapp",8) && (!p[8] || p[8]=='/'));
}
/* All operations return >=0 or -(host errno); wrappers adapt the convention. */
static int64_t do_open(const char *guest,int flags,int mode) {
    if (game_path(guest) && (flags & (3|0x8|0x200|0x400|0x800))) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if ((flags & (3|0x8|0x200|0x400|0x800)) && runtime_savedata_protects(path)) return -EACCES;
    const int save=(flags & (3|0x8|0x200|0x400)) && !(flags & 0x20000) && runtime_savedata_before_change(path);
#ifdef _WIN32
    /* Windows cannot open a directory as a CRT descriptor: directories are listings only. */
    (void)mode;
    HostStat s;
    Listing *dir=NULL;
    int host=-1;
    if (!host_stat(path,&s) && S_ISDIR(s.st_mode)) {
        if (flags&3) return -EISDIR;
        if (!(dir=list_directory(path))) return -EACCES;
    } else if (flags&0x20000) {
        e=errno==ENOENT ? ENOENT : ENOTDIR;
        if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
        return -e;
    } else {
        host=open(path,host_flags(flags)&~O_DIRECTORY,_S_IREAD|_S_IWRITE);
        if (host<0) {
            e=errno;
            if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
            return -e;
        }
        if (host_fstat(host,&s)) memset(&s,0,sizeof(s));
    }
#else
    int host=open(path,host_flags(flags),mode ? mode : 0644);
    if (host<0) {
        e=errno;
        if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
#ifdef __ANDROID__
        else {
            static unsigned fail_logged = 0;
            if (fail_logged < 32) { ++fail_logged; printf("Runtime: open(%s, flags=%#x) failed (errno=%d)\n",guest,flags,e); }
        }
#endif
        return -e;
    }
    struct stat s;
    Listing *dir=NULL;
    if (!fstat(host,&s) && S_ISDIR(s.st_mode)) dir=list_directory(path);
#endif
    /* DCP_FILE_TRACE=1: every file the game opens; Android logs the first 32 opens bounded. */
    static int file_trace=-1;
    if (file_trace<0) { const char *t=getenv("DCP_FILE_TRACE"); file_trace=t && t[0]=='1'; }
#ifdef __ANDROID__
    static unsigned android_open_logged = 0;
    if (file_trace || android_open_logged < 32) {
        ++android_open_logged;
        printf("Runtime: open(%s)%s\n",guest,dir ? " [directory]" : "");
    }
#else
    if (file_trace) printf("Runtime: open(%s)%s\n",guest,dir ? " [directory]" : "");
#endif
    pthread_mutex_lock(&lock);
    int fd=-1;
    for (int i=3;i<MAX_FILES;++i) if (!files[i].used) { fd=i; break; }
    if (fd<0) { pthread_mutex_unlock(&lock); if (host>=0) close(host); free_listing(dir); return -EMFILE; }
    files[fd]=(File){.used=1,.host=host,.save=save && !dir,.dir=dir,.overlay=dir ? NULL : overlay_of(guest)};
    snprintf(files[fd].path,sizeof(files[fd].path),"%s",guest);
    ++opens;
    if (files[fd].save) __atomic_add_fetch(&save_writes,1,__ATOMIC_ACQ_REL);
    pthread_mutex_unlock(&lock);
    return fd;
}
static int64_t do_close(int fd) {
    if (fd>=0 && fd<3) return 0;
    pthread_mutex_lock(&lock);
    File *f=get(fd);
    if (!f) { pthread_mutex_unlock(&lock); return -EBADF; }
    const File closing=*f;
    *f=(File){0};
    pthread_mutex_unlock(&lock);
    if (closing.host>=0) {
        /* The save journal is committed at unmount: the file must be on disk by then. */
        if (closing.save && runtime_savedata_journaling() && fsync(closing.host))
            printf("Runtime: save file %s could not be synced (errno=%d)\n",closing.path,errno);
        close(closing.host);
    }
    free_listing(closing.dir);
    if (closing.save) __atomic_sub_fetch(&save_writes,1,__ATOMIC_ACQ_REL);
    return 0;
}
static int host_fd(int fd) {
    if (fd>=0 && fd<3) return fd;
    File *f=get(fd);
    return f ? f->host : -1;
}
#ifdef _WIN32
/* The CRT reads and writes at most INT_MAX bytes per call. */
static ssize_t host_read(int h,void *buffer,uint64_t size) { return read(h,buffer,(unsigned)(size>0x7ffff000 ? 0x7ffff000 : size)); }
static ssize_t host_write(int h,const void *buffer,uint64_t size) { return write(h,buffer,(unsigned)(size>0x7ffff000 ? 0x7ffff000 : size)); }
#else
#define host_read read
#define host_write write
#endif
/* Pages of the destination may be write-protected for GPU tracking: the kernel's copy then
 * fails with EFAULT instead of faulting to our handler. A user-mode write to each page first
 * goes through the handler, which unprotects it (and records the upcoming write). */
static void touch_for_write(void *buffer,uint64_t size) {
    if (!size) return;
    uintptr_t p=(uintptr_t)buffer & ~(uintptr_t)4095, end=(uintptr_t)buffer+size;
    for (; p<end; p+=4096) {
        volatile unsigned char *b=(volatile unsigned char *)(p<(uintptr_t)buffer ? (uintptr_t)buffer : p);
        *b=*b;
    }
}
/* read, write and lseek share the descriptor's offset, an overlaid read is lseek, pread, lseek, and on Windows pread and
 * pwrite move the offset too (compat_win.c puts it back): each holds its descriptor's lock, so the guest sees every one
 * of them whole, as on the console. */
#define POSITION_LOCKS 64
static pthread_mutex_t position_locks[POSITION_LOCKS];
static pthread_once_t position_locks_once=PTHREAD_ONCE_INIT;
static void position_locks_init(void) {
    for (int i=0;i<POSITION_LOCKS;++i) pthread_mutex_init(&position_locks[i],NULL);
}
static pthread_mutex_t *position_lock(int h) {
    pthread_once(&position_locks_once,position_locks_init);
    return &position_locks[(unsigned)h%POSITION_LOCKS];
}
#ifdef _WIN32
#define POSITIONED_MOVES_OFFSET 1
#else
#define POSITIONED_MOVES_OFFSET 0
#endif
/* The host bytes, zeros past the host file's end, then the overlay's patches on top. */
static int64_t overlay_pread(const File *f,void *buffer,uint64_t size,int64_t offset) {
    const Overlay *o=f->overlay;
    if (offset<0) return -EINVAL;
    if ((uint64_t)offset>=o->length) return 0;
    if (size>o->length-(uint64_t)offset) size=o->length-(uint64_t)offset;
    HostStat s;
    if (host_fstat(f->host,&s)) return -errno;
    uint64_t host_end=(uint64_t)s.st_size, filled=0;
    while (filled<size && (uint64_t)offset+filled<host_end) {
        ssize_t n=pread(f->host,(unsigned char *)buffer+filled,size-filled,offset+(int64_t)filled);
        if (n<0) return -errno;
        if (!n) break;
        filled+=(uint64_t)n;
    }
    memset((unsigned char *)buffer+filled,0,size-filled);
    for (size_t i=0;i<o->count;++i) {
        const OverlayPatch *p=&o->patches[i];
        uint64_t lo=p->offset>(uint64_t)offset ? p->offset : (uint64_t)offset;
        uint64_t hi=p->offset+p->size<(uint64_t)offset+size ? p->offset+p->size : (uint64_t)offset+size;
        if (lo<hi) memcpy((unsigned char *)buffer+(lo-(uint64_t)offset),__atomic_load_n(&p->data,__ATOMIC_ACQUIRE)+(lo-p->offset),hi-lo);
    }
    return (int64_t)size;
}
/* Only told what was read: an observer has no way to change how a read went for the guest. */
typedef void (*ReadObserver)(const char *guest,uint64_t offset,uint64_t size);
static ReadObserver read_observer;
static ReadObserver trace_read_observer;
void runtime_file_set_read_observer(ReadObserver observe) { __atomic_store_n(&read_observer,observe,__ATOMIC_RELEASE); }
void runtime_file_set_trace_read_observer(ReadObserver observe) { __atomic_store_n(&trace_read_observer,observe,__ATOMIC_RELEASE); }
static int reads_observed(void) {
    return __atomic_load_n(&read_observer,__ATOMIC_ACQUIRE) || __atomic_load_n(&trace_read_observer,__ATOMIC_ACQUIRE);
}
/* The host position a read is about to start at, when someone is watching; -1 otherwise. */
static int64_t observed_position(int fd,int h) {
    return fd>=3 && reads_observed() ? host_lseek(h,0,SEEK_CUR) : -1;
}
static int file_path_of(int fd,char *path,size_t size) {
    pthread_mutex_lock(&lock);
    const File *f=get(fd);
    if (f) snprintf(path,size,"%s",f->path);
    pthread_mutex_unlock(&lock);
    return f!=NULL;
}
static void observe_read(int fd,int64_t offset,int64_t n) {
    ReadObserver observe=__atomic_load_n(&read_observer,__ATOMIC_ACQUIRE);
    ReadObserver trace=__atomic_load_n(&trace_read_observer,__ATOMIC_ACQUIRE);
    if ((!observe && !trace) || fd<3 || offset<0 || n<=0) return;
    char path[sizeof(files[0].path)];
    if (!file_path_of(fd,path,sizeof(path))) return;
    if (observe) observe(path,(uint64_t)offset,(uint64_t)n);
    if (trace) trace(path,(uint64_t)offset,(uint64_t)n);
}
static uint64_t read_failures;
uint64_t runtime_file_read_failures(void) { return __atomic_load_n(&read_failures,__ATOMIC_RELAXED); }
/* The guest is told; without this line the log is not. */
static void note_read_failure(int fd,int64_t offset,uint64_t size,int64_t error) {
    if (__atomic_fetch_add(&read_failures,1,__ATOMIC_RELAXED)>=32) return;
    char path[sizeof(files[0].path)]="?";
    file_path_of(fd,path,sizeof(path));
    printf("File: read failed %s offset=%lld size=%llu error=%lld\n",path,(long long)offset,
           (unsigned long long)size,(long long)error);
}
static int64_t do_read(int fd,void *buffer,uint64_t size) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    touch_for_write(buffer,size);
    const File *f=get(fd);
    pthread_mutex_t *position=position_lock(h);
    if (f && f->overlay) {
        pthread_mutex_lock(position);
        const int64_t at=host_lseek(h,0,SEEK_CUR);
        int64_t n=at<0 ? -errno : overlay_pread(f,buffer,size,at);
        const int moved=at>=0 && (n<=0 || host_lseek(h,at+n,SEEK_SET)>=0);
        const int64_t error=moved ? 0 : -errno;
        pthread_mutex_unlock(position);
        if (at<0) return error;
        if (n<0) note_read_failure(fd,at,size,n);
        if (!moved) return error;
        if (n>0) { __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED); }
        observe_read(fd,at,n);
        return n;
    }
    pthread_mutex_lock(position);
    const int64_t at=observed_position(fd,h);
    ssize_t n=host_read(h,buffer,size);
    const int e=n<0 ? errno : 0;
    pthread_mutex_unlock(position);
    if (n<0) { note_read_failure(fd,at,size,-e); return -e; }
    __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED);
    observe_read(fd,at,n);
    return n;
}
static int64_t do_pread(int fd,void *buffer,uint64_t size,int64_t offset) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    touch_for_write(buffer,size);
    const File *f=get(fd);
    pthread_mutex_t *position=POSITIONED_MOVES_OFFSET ? position_lock(h) : NULL;
    if (f && f->overlay) {
        if (position) pthread_mutex_lock(position);
        int64_t n=overlay_pread(f,buffer,size,offset);
        if (position) pthread_mutex_unlock(position);
        if (n<0) note_read_failure(fd,offset,size,n);
        if (n>0) { __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED); }
        observe_read(fd,offset,n);
        return n;
    }
    if (position) pthread_mutex_lock(position);
    ssize_t n=pread(h,buffer,size,offset);
    const int e=n<0 ? errno : 0;
    if (position) pthread_mutex_unlock(position);
    if (n<0) { note_read_failure(fd,offset,size,-e); return -e; }
    __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED);
    observe_read(fd,offset,n);
    return n;
}
static int64_t do_write(int fd,const void *buffer,uint64_t size) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    pthread_mutex_lock(position_lock(h));
    ssize_t n=host_write(h,buffer,size);
    const int e=n<0 ? errno : 0;
    pthread_mutex_unlock(position_lock(h));
    if (n<0) return -e;
    __atomic_add_fetch(&writes,1,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_pwrite(int fd,const void *buffer,uint64_t size,int64_t offset) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    pthread_mutex_t *position=POSITIONED_MOVES_OFFSET ? position_lock(h) : NULL;
    if (position) pthread_mutex_lock(position);
    ssize_t n=pwrite(h,buffer,size,offset);
    const int e=n<0 ? errno : 0;
    if (position) pthread_mutex_unlock(position);
    return n<0 ? -e : n;
}
static int64_t do_lseek(int fd,int64_t offset,int whence) {
    File *f=get(fd);
    if (!f) return -EBADF;
    if (whence<0 || whence>2) return -EINVAL;
    if (f->dir) {
        /* Directory offsets are entry indices for getdirentries. */
        if (whence==0 && offset>=0) { f->position=(size_t)offset; return offset; }
        return -EINVAL;
    }
    if (f->overlay && whence==2) { offset+=(int64_t)f->overlay->length; whence=0; }
    pthread_mutex_lock(position_lock(f->host));
    int64_t r=host_lseek(f->host,offset,whence);
    const int e=r<0 ? errno : 0;
    pthread_mutex_unlock(position_lock(f->host));
    return r<0 ? -e : r;
}
static int64_t do_fstat(int fd,GuestStat *out) {
    int h=host_fd(fd);
    HostStat s;
#ifdef _WIN32
    if (h<0) { /* directory: a listing only, stat the path it was opened with */
        File *f=get(fd); char path[1024];
        if (!f || !f->dir) return -EBADF;
        if (!out) return -EFAULT;
        if (translate(f->path,path,sizeof(path)) || host_stat(path,&s)) return -EBADF;
        convert_stat(&s,out); return 0;
    }
#else
    if (h<0) return -EBADF;
#endif
    if (!out) return -EFAULT;
    if (host_fstat(h,&s)) return -errno;
    convert_stat(&s,out);
    const File *f=get(fd);
    if (f && f->overlay) { out->size=(int64_t)f->overlay->length; out->blocks=(out->size+511)/512; }
    return 0;
}
static int64_t do_stat(const char *guest,GuestStat *out) {
    char path[1024]; HostStat s;
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (!out) return -EFAULT;
    if (host_stat(path,&s)) return -errno;
    convert_stat(&s,out);
    const Overlay *o=overlay_of(guest);
    if (o && !S_ISDIR(s.st_mode)) { out->size=(int64_t)o->length; out->blocks=(out->size+511)/512; }
    return 0;
}
static int64_t do_getdents(int fd,char *buffer,uint64_t size,int64_t *basep) {
    pthread_mutex_lock(&lock);
    File *f=get(fd);
    int64_t result=0;
    if (!f) result=-EBADF;
    else if (!f->dir) result=-EINVAL;
    else if (!buffer) result=-EFAULT;
    else if (size<512) result=-EINVAL;
    else {
        if (basep) *basep=(int64_t)f->position;
        uint64_t written=0;
        while (f->position<f->dir->count) {
            const char *name=f->dir->names+f->dir->offsets[f->position];
            size_t n=strlen(name); if (n>255) n=255;
            uint16_t reclen=(uint16_t)((8+n+1+7)&~(size_t)7);
            if (written+reclen>size) break;
            char *p=buffer+written;
            memset(p,0,reclen);
            uint32_t ino=(uint32_t)f->position+1;
            memcpy(p,&ino,4); memcpy(p+4,&reclen,2);
            p[6]=(char)f->dir->types[f->position]; p[7]=(char)n;
            memcpy(p+8,name,n);
            written+=reclen; ++f->position;
        }
        result=(int64_t)written;
    }
    pthread_mutex_unlock(&lock);
    return result;
}
static int64_t path_op(const char *guest,int op,int mode) {
    if (game_path(guest)) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (runtime_savedata_protects(path)) return -EACCES;
    if (op==2) runtime_savedata_before_change(path);
    int r= op==0 ? mkdir(path,mode ? mode : 0755) : op==1 ? rmdir(path) : unlink(path);
    return r ? -errno : 0;
}
static int64_t do_rename(const char *from,const char *to) {
    if (game_path(from) || game_path(to)) return -EROFS;
    char a[1024],b[1024];
    int e=translate(from,a,sizeof(a));
    if (!e) e=translate(to,b,sizeof(b));
    if (e) return -e;
    if (runtime_savedata_protects(a) || runtime_savedata_protects(b)) return -EACCES;
    runtime_savedata_before_change(a);
    runtime_savedata_before_change(b);
#ifdef _WIN32
    /* POSIX rename replaces an existing target; the CRT's fails. */
    return MoveFileExA(a,b,MOVEFILE_REPLACE_EXISTING) ? 0 : -compat_errno_from_win32(GetLastError());
#else
    return rename(a,b) ? -errno : 0;
#endif
}
static int64_t do_ftruncate(int fd,int64_t length) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
#ifdef _WIN32
    return _chsize_s(h,length) ? -errno : 0;
#else
    return ftruncate(h,length) ? -errno : 0;
#endif
}
static int64_t do_truncate(const char *guest,int64_t length) {
    if (game_path(guest)) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (runtime_savedata_protects(path)) return -EACCES;
    runtime_savedata_before_change(path);
#ifdef _WIN32
    int h=open(path,O_RDWR|O_BINARY);
    if (h<0) return -errno;
    int r=_chsize_s(h,length) ? -errno : 0;
    close(h);
    return r;
#else
    return truncate(path,length) ? -errno : 0;
#endif
}
static int64_t do_fsync(int fd) { int h=host_fd(fd); if (h<0) return -EBADF; return fsync(h) ? -errno : 0; }
static int64_t do_access(const char *guest,int mode) {
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
#ifdef _WIN32
    return access(path,mode&6) ? -errno : 0; /* X_OK is invalid for the CRT */
#else
    return access(path,mode&7) ? -errno : 0;
#endif
}

/* Convention adapters: sceKernel* -> Orbis error codes, POSIX -> -1 + errno. */
static int64_t sce(int64_t r) { return r<0 ? ERR(runtime_guest_errno((int)-r)) : r; }
static int64_t posix(int64_t r) { if (r<0) { *runtime_errno()=runtime_guest_errno((int)-r); return -1; } return r; }
#define PAIR(name,params,args) \
    static ABI int64_t sce_##name params { return sce(do_##name args); } \
    static ABI int64_t posix_##name params { return posix(do_##name args); }
PAIR(open,(const char *p,int f,int m),(p,f,m))
PAIR(close,(int fd),(fd))
PAIR(read,(int fd,void *b,uint64_t n),(fd,b,n))
PAIR(pread,(int fd,void *b,uint64_t n,int64_t o),(fd,b,n,o))
PAIR(write,(int fd,const void *b,uint64_t n),(fd,b,n))
PAIR(pwrite,(int fd,const void *b,uint64_t n,int64_t o),(fd,b,n,o))
PAIR(lseek,(int fd,int64_t o,int w),(fd,o,w))
PAIR(fstat,(int fd,GuestStat *s),(fd,s))
PAIR(stat,(const char *p,GuestStat *s),(p,s))
PAIR(getdents,(int fd,char *b,uint64_t n,int64_t *base),(fd,b,n,base))
PAIR(rename,(const char *a,const char *b),(a,b))
PAIR(ftruncate,(int fd,int64_t l),(fd,l))
PAIR(truncate,(const char *p,int64_t l),(p,l))
PAIR(fsync,(int fd),(fd))
static ABI int64_t posix_access(const char *p,int m) { return posix(do_access(p,m)); }
static ABI int64_t sce_mkdir(const char *p,int m) { return sce(path_op(p,0,m)); }
static ABI int64_t posix_mkdir(const char *p,int m) { return posix(path_op(p,0,m)); }
static ABI int64_t sce_rmdir(const char *p) { return sce(path_op(p,1,0)); }
static ABI int64_t posix_rmdir(const char *p) { return posix(path_op(p,1,0)); }
static ABI int64_t sce_unlink(const char *p) { return sce(path_op(p,2,0)); }
static ABI int64_t posix_unlink(const char *p) { return posix(path_op(p,2,0)); }
static ABI int32_t sce_check_reachability(const char *p) {
    GuestStat s; return (int32_t)sce(do_stat(p,&s));
}

static const RuntimeExport exports[]={
    {"sceKernelOpen",sce_open}, {"open",posix_open}, {"_open",posix_open},
    {"sceKernelClose",sce_close}, {"close",posix_close}, {"_close",posix_close},
    {"sceKernelRead",sce_read}, {"read",posix_read}, {"_read",posix_read},
    {"sceKernelPread",sce_pread}, {"pread",posix_pread},
    {"sceKernelWrite",sce_write}, {"write",posix_write}, {"_write",posix_write},
    {"sceKernelPwrite",sce_pwrite}, {"pwrite",posix_pwrite},
    {"sceKernelLseek",sce_lseek}, {"lseek",posix_lseek},
    {"sceKernelFstat",sce_fstat}, {"fstat",posix_fstat},
    {"sceKernelStat",sce_stat}, {"stat",posix_stat},
    {"sceKernelGetdirentries",sce_getdents}, {"getdirentries",posix_getdents},
    {"sceKernelRename",sce_rename}, {"rename",posix_rename},
    {"sceKernelFtruncate",sce_ftruncate}, {"ftruncate",posix_ftruncate},
    {"sceKernelTruncate",sce_truncate}, {"truncate",posix_truncate},
    {"sceKernelFsync",sce_fsync}, {"fsync",posix_fsync},
    {"access",posix_access}, {"sceKernelCheckReachability",sce_check_reachability},
    {"sceKernelMkdir",sce_mkdir}, {"mkdir",posix_mkdir},
    {"sceKernelRmdir",sce_rmdir}, {"rmdir",posix_rmdir},
    {"sceKernelUnlink",sce_unlink}, {"unlink",posix_unlink},
};
uintptr_t runtime_file_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
/* Host-side helpers for other modules (e.g. SaveData, Fios). */
int64_t runtime_file_open(const char *p,int f,int m) { return do_open(p,f,m); }
int64_t runtime_file_close(int fd) { return do_close(fd); }
int64_t runtime_file_read(int fd,void *b,uint64_t n) { return do_read(fd,b,n); }
int64_t runtime_file_pread(int fd,void *b,uint64_t n,int64_t o) { return do_pread(fd,b,n,o); }
int64_t runtime_file_write(int fd,const void *b,uint64_t n) { return do_write(fd,b,n); }
int64_t runtime_file_lseek(int fd,int64_t o,int w) { return do_lseek(fd,o,w); }
int64_t runtime_file_stat(const char *p,void *s) { return do_stat(p,s); }
int64_t runtime_file_fstat(int fd,void *s) { return do_fstat(fd,s); }
int64_t runtime_file_getdents(int fd,char *b,uint64_t n,int64_t *base) { return do_getdents(fd,b,n,base); }
int runtime_file_translate(const char *guest,char *out,size_t size) { return translate(guest,out,size); }
void runtime_file_counts(size_t *opens_out, size_t *reads_out, uint64_t *bytes_read_out, size_t *missing_out) {
    if (opens_out) *opens_out = __atomic_load_n(&opens, __ATOMIC_RELAXED);
    if (reads_out) *reads_out = __atomic_load_n(&reads, __ATOMIC_RELAXED);
    if (bytes_read_out) *bytes_read_out = __atomic_load_n(&bytes_read, __ATOMIC_RELAXED);
    if (missing_out) *missing_out = __atomic_load_n(&missing, __ATOMIC_RELAXED);
}
void runtime_file_report(void) {
    printf("Runtime: files opened=%zu, reads=%zu (%llu bytes), writes=%zu, not found=%zu\n",
           opens,reads,(unsigned long long)bytes_read,writes,missing);
}
