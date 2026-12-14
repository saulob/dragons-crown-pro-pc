/* libSceSaveData on host directories:
 *   <user>/savedata/<user id>/<title id>/<dir name>/        files the game writes
 *   <user>/savedata/<user id>/<title id>/<dir name>.sce_sys/ param.bin, icon0.png
 *   <user>/savedata/<user id>/<title id>.memory/memory.dat  SaveDataMemory
 * A mounted directory appears to the guest as /savedata0../savedata15.
 * Metadata lives beside the directory so the guest's own files are untouched. */
#define _GNU_SOURCE
#include "runtime.h"
#include "save_journal.h"
#include "startup_phase.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <dirent.h>
#include <errno.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#ifndef _WIN32
#include <ftw.h>
#endif

#define ERR_PARAMETER ((int32_t)0x809F0000)
#define ERR_NOT_INITIALIZED ((int32_t)0x809F0001)
#define ERR_NOT_MOUNTED ((int32_t)0x809F0004)
#define ERR_EXISTS ((int32_t)0x809F0007)
#define ERR_NOT_FOUND ((int32_t)0x809F0008)
#define ERR_INTERNAL ((int32_t)0x809F000B)
#define ERR_MOUNT_FULL ((int32_t)0x809F000C)
#define ERR_BAD_MOUNTED ((int32_t)0x809F000D)
#define ERR_INVALID_USER ((int32_t)0x809F0011)
#define ERR_MEMORY_NOT_READY ((int32_t)0x809F0012)
#define MODE_RDONLY 1
#define MODE_CREATE 4
#define MODE_COPY_ICON 16
#define MODE_CREATE2 32
#define SLOTS 16

typedef struct { char data[10]; char pad[6]; } TitleId;
typedef struct { char data[32]; } DirName;
typedef struct { char data[16]; } MountPoint;
typedef struct {
    char title[128], subtitle[128], detail[1024];
    uint32_t user_param; int32_t pad;
    int64_t mtime;
    uint8_t reserved[32];
} Param;
typedef struct { int32_t user; int32_t pad; const TitleId *title; const DirName *dir; const void *fingerprint;
                 uint64_t blocks; uint32_t mode; uint8_t reserved[32]; } Mount1;
typedef struct { int32_t user; int32_t pad; const DirName *dir; uint64_t blocks; uint32_t mode;
                 uint8_t reserved[32]; int32_t pad2; } Mount2;
typedef struct { MountPoint point; uint64_t required_blocks; uint32_t unused, status; uint8_t reserved[28]; int32_t pad; } MountResult;
typedef struct { int32_t user; int32_t pad; const TitleId *title; const DirName *dir; uint32_t unused;
                 uint8_t reserved[32]; int32_t pad2; } Delete;
typedef struct { int32_t user; int32_t pad; const TitleId *title; const DirName *dir; uint32_t key, order;
                 uint8_t reserved[32]; } SearchCond;
typedef struct { uint64_t blocks, free_blocks; uint8_t reserved[32]; } SearchInfo;
typedef struct { uint32_t hits; int32_t pad; DirName *names; uint32_t names_capacity, set_count;
                 Param *params; SearchInfo *infos; uint8_t reserved[12]; int32_t pad2; } SearchResult;
typedef struct { const void *buffer; uint64_t buffer_size, data_size; uint8_t reserved[32]; } Icon;
_Static_assert(sizeof(Param)==1328,"OrbisSaveDataParam layout");
_Static_assert(sizeof(Mount1)==80 && sizeof(Mount2)==64,"OrbisSaveDataMount layouts");
_Static_assert(sizeof(MountResult)==64,"OrbisSaveDataMountResult layout");
_Static_assert(sizeof(SearchCond)==64 && sizeof(SearchResult)==56,"dir name search layouts");

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int initialized;
static char title_id[16]="UNKNOWN";
#define JOURNAL_FILES 64
typedef struct { long long size, mtime; int exists; } SaveStamp;
static struct {
    int used, writable, journal_count, campaign;
    char host[700], meta[700], title[16], dir[33];
    uint64_t blocks;
    uint32_t journaled[JOURNAL_FILES];
    SaveStamp save0;
} slots[SLOTS];
static void (*campaign_written)(const char *title, const char *dir);
static char memory_path[720];
static uint64_t memory_size;
static int32_t memory_user;
static atomic_int isolated;
static size_t mounts_done, memory_writes;
static char campaign_title[16], campaign_dir[33];
static atomic_uint campaign_generation;

void runtime_savedata_configure(const char *title) {
    if (title && *title) snprintf(title_id,sizeof(title_id),"%s",title);
}
const char *runtime_savedata_title(void) { return strcmp(title_id,"UNKNOWN") ? title_id : NULL; }

static int make_dirs(const char *path) {
    char buffer[700];
    snprintf(buffer,sizeof(buffer),"%s",path);
    for (char *p=buffer+1;*p;++p) if (*p=='/') { *p=0; mkdir(buffer,0755); *p='/'; }
    return mkdir(buffer,0755) && errno!=EEXIST ? -1 : 0;
}
#define CAMPAIGN_SAVES "savedata"
#define ISOLATED_SAVES "boss_battle/savedata"
static void root(int32_t user, const char *title, char *out, size_t size) {
    snprintf(out,size,"%s/%s/%d/%s",runtime_file_user_dir(),atomic_load(&isolated) ? ISOLATED_SAVES : CAMPAIGN_SAVES,user,
             title && *title ? title : title_id);
}
static int valid_name(const char *name, size_t max) {
    size_t n=strnlen(name,max);
    if (!n || n==max) return 0;
    for (size_t i=0;i<n;++i) if (name[i]=='/' || name[i]=='\\' || (name[i]=='.' && (i==0 || name[i-1]=='.'))) return 0;
    return 1;
}
static void write_param(const char *meta, const Param *p) {
    char path[700]; snprintf(path,sizeof(path),"%s/param.bin",meta);
    FILE *f=fopen(path,"wb");
    if (f) { Param copy=*p; copy.mtime=time(NULL); fwrite(&copy,sizeof(copy),1,f); fclose(f); }
}
static int read_param(const char *meta, Param *p) {
    char path[700]; snprintf(path,sizeof(path),"%s/param.bin",meta);
    memset(p,0,sizeof(*p));
    FILE *f=fopen(path,"rb");
    if (!f) return -1;
    size_t n=fread(p,sizeof(*p),1,f); fclose(f);
    struct stat st;
    if (!stat(path,&st)) p->mtime=st.st_mtime;
    return n==1 ? 0 : -1;
}
#ifdef _WIN32
static void remove_tree(const char *path) { compat_remove_tree(path); }
#else
static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw; return remove(path);
}
static void remove_tree(const char *path) { nftw(path,remove_entry,16,FTW_DEPTH|FTW_PHYS); }
#endif

static int copy_file(const char *from, const char *to) {
    FILE *in=fopen(from,"rb");
    if (!in) return -1;
    FILE *out=fopen(to,"wb");
    if (!out) { fclose(in); return -1; }
    char buffer[65536];
    size_t n;
    int ok=1;
    while (ok && (n=fread(buffer,1,sizeof(buffer),in))>0) ok=fwrite(buffer,1,n,out)==n;
    if (ferror(in)) ok=0;
    fclose(in);
    if (fclose(out)) ok=0;
    return ok ? 0 : -1;
}
static int copy_tree(const char *from, const char *to) {
    struct stat st;
    if (stat(from,&st)) return errno==ENOENT ? 0 : -1;
    if (make_dirs(to)) return -1;
    DIR *d=opendir(from);
    if (!d) return -1;
    int r=0;
    for (struct dirent *e; !r && (e=readdir(d));) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        char a[1100], b[1100];
        snprintf(a,sizeof(a),"%s/%s",from,e->d_name);
        snprintf(b,sizeof(b),"%s/%s",to,e->d_name);
        if (stat(a,&st)) r=-1;
        else if (S_ISDIR(st.st_mode)) r=copy_tree(a,b);
        else if (S_ISREG(st.st_mode)) r=copy_file(a,b);
    }
    closedir(d);
    return r;
}
static void point_memory_at_root(void) {
    if (!memory_size) return;
    char base[600];
    root(memory_user,NULL,base,sizeof(base));
    snprintf(memory_path,sizeof(memory_path),"%s.memory/memory.dat",base);
}
/* Boss Battle: until runtime_savedata_release() every save operation uses a fresh copy of the campaign saves. */
int runtime_savedata_isolate(void) {
    char campaign[600], copy[600];
    snprintf(campaign,sizeof(campaign),"%s/%s",runtime_file_user_dir(),CAMPAIGN_SAVES);
    snprintf(copy,sizeof(copy),"%s/%s",runtime_file_user_dir(),ISOLATED_SAVES);
    pthread_mutex_lock(&lock);
    if (atomic_load(&isolated)) { pthread_mutex_unlock(&lock); return 1; }
    for (int i=0;i<SLOTS;++i) if (slots[i].used) {
        pthread_mutex_unlock(&lock);
        puts("Runtime: save data not isolated: a save is mounted right now");
        return 0;
    }
    remove_tree(copy);
    const int ok=!make_dirs(copy) && !copy_tree(campaign,copy);
    if (ok) {
        atomic_store(&isolated,1);
        point_memory_at_root();
    } else {
        remove_tree(copy);
    }
    pthread_mutex_unlock(&lock);
    printf("Runtime: save data %s: campaign saves read-only, session copy in %s\n",ok ? "isolated" : "NOT isolated",
           ISOLATED_SAVES);
    return ok;
}
/* A save mounted from the copy keeps its host path until it is unmounted; only new operations reach the campaign. */
void runtime_savedata_release(void) {
    pthread_mutex_lock(&lock);
    const int was=atomic_exchange(&isolated,0);
    if (was) point_memory_at_root();
    pthread_mutex_unlock(&lock);
    if (was) puts("Runtime: save data released: campaign saves writable again");
}
int runtime_savedata_isolated(void) { return atomic_load(&isolated); }
void runtime_savedata_set_campaign_written(void (*sink)(const char *title, const char *dir)) { campaign_written=sink; }
static SaveStamp save0_stamp(const char *host) {
    char path[720];
    snprintf(path,sizeof(path),"%s/SAVE0.DAT",host);
    struct stat st;
    SaveStamp stamp={0,0,0};
    if (!stat(path,&st)) stamp=(SaveStamp){(long long)st.st_size,(long long)st.st_mtime,1};
    return stamp;
}
/* Called with the lock held, for a mount outside the Boss Battle copy. */
static void note_campaign(const char *title, const char *dir) {
    if (!strcmp(campaign_title,title) && !strcmp(campaign_dir,dir)) return;
    snprintf(campaign_title,sizeof(campaign_title),"%s",title);
    snprintf(campaign_dir,sizeof(campaign_dir),"%s",dir);
    atomic_fetch_add(&campaign_generation,1);
}
unsigned runtime_savedata_campaign(char *title, size_t title_size, char *dir, size_t dir_size) {
    pthread_mutex_lock(&lock);
    const unsigned generation=atomic_load(&campaign_generation);
    if (generation) {
        snprintf(title,title_size,"%s",campaign_title);
        snprintf(dir,dir_size,"%s",campaign_dir);
    }
    pthread_mutex_unlock(&lock);
    return generation;
}
unsigned runtime_savedata_campaign_marker(void) {
    return atomic_load(&isolated) ? 0 : atomic_load(&campaign_generation);
}
/* 1 for a host path inside the campaign saves while they are isolated: nothing may write there. */
int runtime_savedata_protects(const char *host_path) {
    if (!atomic_load(&isolated) || !host_path) return 0;
    char campaign[620];
    const int n=snprintf(campaign,sizeof(campaign),"%s/%s/",runtime_file_user_dir(),CAMPAIGN_SAVES);
    return n>0 && !strncmp(host_path,campaign,(size_t)n);
}
/* A mount, open or param write within this window keeps a read-write save busy: the steps of one save follow closely. */
#define SAVE_SETTLE_MS 2000
static atomic_llong save_activity_ms;
static long long monotonic_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (long long)t.tv_sec*1000+t.tv_nsec/1000000;
}
static void note_save_activity(void) { atomic_store(&save_activity_ms,monotonic_ms()); }

/* The save journal (Android, src/save_journal.h): files are written in place as on desktop; a mount that finds a journal
 * (the process stopped mid-save) puts every recorded file back first. */
static atomic_int journal_enabled;
void runtime_savedata_set_journal(int enabled) { atomic_store(&journal_enabled,enabled!=0); }
int runtime_savedata_journaling(void) { return atomic_load(&journal_enabled); }
static void journal_rollback(const char *host, const char *meta) {
    int restored=0;
    const int failed=save_journal_recover(host,meta,&restored);
    if (failed<0) return;
    printf("Runtime: save data at %s was left mid-save: %d file(s) restored%s\n",host,restored,
           failed ? ", some could not be, the journal is kept" : "");
}
int runtime_savedata_before_change(const char *host_path) {
    if (!host_path) return 0;
    int found=0;
    pthread_mutex_lock(&lock);
    for (int i=0;i<SLOTS && !found;++i) {
        if (!slots[i].used || !slots[i].writable) continue;
        const size_t n=strlen(slots[i].host);
        if (strncmp(host_path,slots[i].host,n) || host_path[n]!='/' || !host_path[n+1]) continue;
        found=1;
        if (!atomic_load(&journal_enabled)) break;
        const char *relative=host_path+n+1;
        const uint32_t hash=save_journal_hash(relative);
        int known=0;
        for (int k=0;k<slots[i].journal_count;++k) known|=slots[i].journaled[k]==hash;
        if (known) break;
        char dir[760];
        save_journal_dir(slots[i].meta,dir,sizeof(dir));
        if (slots[i].journal_count==JOURNAL_FILES || make_dirs(dir) || save_journal_record(slots[i].meta,host_path,relative))
            printf("Runtime: save journal unavailable for %s; this save is not protected against a stop\n",host_path);
        else slots[i].journaled[slots[i].journal_count++]=hash;
    }
    pthread_mutex_unlock(&lock);
    if (found) note_save_activity();
    return found;
}
int runtime_savedata_busy(void) {
    if (runtime_file_save_writes()>0) return 1;
    int writable=0;
    pthread_mutex_lock(&lock);
    for (int i=0;i<SLOTS;++i) writable|=slots[i].used && slots[i].writable;
    pthread_mutex_unlock(&lock);
    return writable && monotonic_ms()-atomic_load(&save_activity_ms)<SAVE_SETTLE_MS;
}

/* A save's param (title, subtitle, date) for the save dialog; 0 when it exists. */
int runtime_savedata_param(int32_t user, const char *dir, void *param) {
    if (!valid_name(dir,32)) return -1;
    char base[600], meta[680];
    root(user,NULL,base,sizeof(base));
    snprintf(meta,sizeof(meta),"%s/%s.sce_sys",base,dir);
    return read_param(meta,(Param *)param);
}
/* Host path of a save's icon0.png (the location picture in the save dialog); 0 when named. */
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size) {
    if (!valid_name(dir,32)) return -1;
    char base[600];
    root(user,NULL,base,sizeof(base));
    snprintf(out,size,"%s/%s.sce_sys/icon0.png",base,dir);
    return 0;
}
static ABI int32_t save_initialize(const void *param) { (void)param; initialized=1; return 0; }
static ABI int32_t save_terminate(void) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    initialized=0; return 0;
}
static int32_t mount(int32_t user, const char *title, const DirName *dir, uint64_t blocks, uint32_t mode, MountResult *result) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (user<0) return ERR_INVALID_USER;
    if (!dir || !result || !valid_name(dir->data,sizeof(dir->data))) return ERR_PARAMETER;
    char base[600], host[640], meta[680];
    root(user,title,base,sizeof(base));
    snprintf(host,sizeof(host),"%s/%s",base,dir->data);
    snprintf(meta,sizeof(meta),"%s/%s.sce_sys",base,dir->data);
    struct stat st;
    int exists=!stat(host,&st) && S_ISDIR(st.st_mode);
    if ((mode & MODE_CREATE) && exists) return ERR_EXISTS;
    if (!(mode & (MODE_CREATE|MODE_CREATE2)) && !exists) return ERR_NOT_FOUND;
    pthread_mutex_lock(&lock);
    int slot=-1;
    for (int i=0;i<SLOTS;++i) {
        if (slots[i].used && !strcmp(slots[i].host,host)) { pthread_mutex_unlock(&lock); return ERR_BAD_MOUNTED; }
        if (!slots[i].used && slot<0) slot=i;
    }
    if (slot<0) { pthread_mutex_unlock(&lock); return ERR_MOUNT_FULL; }
    if (exists) journal_rollback(host,meta);
    if (!exists && (make_dirs(host) || make_dirs(meta))) { pthread_mutex_unlock(&lock); return ERR_INTERNAL; }
    if (!exists) { Param empty={0}; write_param(meta,&empty); }
    slots[slot].used=1;
    slots[slot].writable=!(mode & MODE_RDONLY);
    slots[slot].journal_count=0;
    slots[slot].blocks=blocks;
    slots[slot].campaign=!atomic_load(&isolated);
    snprintf(slots[slot].host,sizeof(slots[slot].host),"%s",host);
    snprintf(slots[slot].meta,sizeof(slots[slot].meta),"%s",meta);
    snprintf(slots[slot].title,sizeof(slots[slot].title),"%s",title && *title ? title : title_id);
    snprintf(slots[slot].dir,sizeof(slots[slot].dir),"%s",dir->data);
    slots[slot].save0=save0_stamp(host);
    memset(result,0,sizeof(*result));
    char point[32];
    snprintf(point,sizeof(point),"/savedata%d",slot&15);
    memcpy(result->point.data,point,strlen(point)+1);
    result->status=exists ? 0 : 1; /* CREATED */
    runtime_file_mount(result->point.data,host);
    if (!atomic_load(&isolated)) note_campaign(title && *title ? title : title_id,dir->data);
    ++mounts_done;
    pthread_mutex_unlock(&lock);
    printf("Runtime: save data '%s' mounted at %s (%s%s)\n",dir->data,result->point.data,
           exists ? "existing" : "created",(mode & MODE_RDONLY) ? ", read-only" : "");
    if (!(mode & MODE_RDONLY)) note_save_activity();
    return 0;
}
/* A failed mount is logged with its directory name (when the request named one), error and mode: otherwise a save
 * the game could not write is invisible. Shared by save_mount and save_mount2 so neither logs on its own. */
static void log_mount_failure(const DirName *dir, uint32_t mode, int32_t error) {
    char name[33];
    snprintf(name,sizeof(name),"%s",dir && valid_name(dir->data,sizeof(dir->data)) ? dir->data : "(unnamed)");
    printf("Runtime: save data mount '%s' failed (error=%#x, mode=%#x)\n",name,(unsigned)error,mode);
}
static int32_t mount_logged(int32_t user, const char *title, const DirName *dir, uint64_t blocks, uint32_t mode, MountResult *result) {
    int32_t r=mount(user,title,dir,blocks,mode,result);
    dcp_startup_milestone(DCP_MILESTONE_SAVE_CHECK);
    if (r) log_mount_failure(dir,mode,r);
    return r;
}
static ABI int32_t save_mount(const Mount1 *m, MountResult *result) {
    if (!m) return ERR_PARAMETER;
    return mount_logged(m->user,m->title ? m->title->data : NULL,m->dir,m->blocks,m->mode,result);
}
static ABI int32_t save_mount2(const Mount2 *m, MountResult *result) {
    if (!m) return ERR_PARAMETER;
    return mount_logged(m->user,NULL,m->dir,m->blocks,m->mode,result);
}
static int slot_of(const MountPoint *point) {
    if (!point || strncmp(point->data,"/savedata",9)) return -1;
    int slot=atoi(point->data+9);
    return slot>=0 && slot<SLOTS && slots[slot].used ? slot : -1;
}
static ABI int32_t save_umount(const MountPoint *point) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    pthread_mutex_lock(&lock);
    int slot=slot_of(point);
    const int writable=slot>=0 && slots[slot].writable;
    int written=0;
    char title[16]="", dir[33]="";
    if (slot>=0) {
        runtime_file_unmount(point->data);
        if (writable && slots[slot].journal_count) {
            runtime_file_sync_saves();
            save_journal_clear(slots[slot].meta);
        }
        if (writable && slots[slot].campaign && campaign_written) {
            const SaveStamp now=save0_stamp(slots[slot].host), was=slots[slot].save0;
            written=now.exists && (!was.exists || now.size!=was.size || now.mtime!=was.mtime);
            snprintf(title,sizeof(title),"%s",slots[slot].title);
            snprintf(dir,sizeof(dir),"%s",slots[slot].dir);
        }
        slots[slot].used=0;
        slots[slot].writable=0;
        slots[slot].journal_count=0;
    }
    pthread_mutex_unlock(&lock);
    if (writable) note_save_activity();
    if (written) campaign_written(title,dir);
    return slot>=0 ? 0 : ERR_NOT_FOUND;
}
#define BLOCK_SIZE 32768
static uint64_t used_blocks(const char *dir) {
    uint64_t bytes=0;
    DIR *d=opendir(dir);
    if (!d) return 0;
    for (struct dirent *e;(e=readdir(d));) {
        char path[1100]; struct stat st;
        snprintf(path,sizeof(path),"%s/%s",dir,e->d_name);
        if (strcmp(e->d_name,".") && strcmp(e->d_name,"..") && !stat(path,&st) && S_ISREG(st.st_mode)) bytes+=(uint64_t)st.st_size;
    }
    closedir(d);
    return (bytes+BLOCK_SIZE-1)/BLOCK_SIZE;
}
static ABI int32_t save_get_mount_info(const MountPoint *point, SearchInfo *info) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!info) return ERR_PARAMETER;
    pthread_mutex_lock(&lock);
    int slot=slot_of(point);
    if (slot<0) { pthread_mutex_unlock(&lock); return ERR_NOT_MOUNTED; }
    uint64_t used=used_blocks(slots[slot].host), total=slots[slot].blocks>used ? slots[slot].blocks : used;
    pthread_mutex_unlock(&lock);
    memset(info,0,sizeof(*info));
    info->blocks=total; info->free_blocks=total-used;
    return 0;
}
static ABI int32_t save_set_param(const MountPoint *point, uint32_t type, const void *buffer, uint64_t size) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!buffer) return ERR_PARAMETER;
    pthread_mutex_lock(&lock);
    int slot=slot_of(point);
    if (slot<0) { pthread_mutex_unlock(&lock); return ERR_NOT_MOUNTED; }
    Param p; read_param(slots[slot].meta,&p);
    switch (type) {
    case 0: if (size<sizeof(Param)) goto bad; memcpy(&p,buffer,sizeof(p)); break;     /* ALL */
    case 1: snprintf(p.title,sizeof(p.title),"%.*s",(int)size,(const char *)buffer); break;
    case 2: snprintf(p.subtitle,sizeof(p.subtitle),"%.*s",(int)size,(const char *)buffer); break;
    case 3: snprintf(p.detail,sizeof(p.detail),"%.*s",(int)size,(const char *)buffer); break;
    case 4: if (size<4) goto bad; memcpy(&p.user_param,buffer,4); break;
    default: goto bad;
    }
    write_param(slots[slot].meta,&p);
    pthread_mutex_unlock(&lock);
    note_save_activity();
    return 0;
bad:
    pthread_mutex_unlock(&lock);
    return ERR_PARAMETER;
}
static ABI int32_t save_icon(const MountPoint *point, const Icon *icon) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!icon || !icon->buffer) return ERR_PARAMETER;
    pthread_mutex_lock(&lock);
    int slot=slot_of(point);
    int32_t r=ERR_NOT_MOUNTED;
    if (slot>=0) {
        char path[700]; snprintf(path,sizeof(path),"%s/icon0.png",slots[slot].meta);
        FILE *f=fopen(path,"wb");
        r=f && fwrite(icon->buffer,1,icon->data_size,f)==icon->data_size ? 0 : ERR_INTERNAL;
        if (f) fclose(f);
    }
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t save_delete(const Delete *d) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!d || !d->dir || !valid_name(d->dir->data,sizeof(d->dir->data))) return ERR_PARAMETER;
    char base[600], host[640], meta[680];
    root(d->user,d->title ? d->title->data : NULL,base,sizeof(base));
    snprintf(host,sizeof(host),"%s/%s",base,d->dir->data);
    snprintf(meta,sizeof(meta),"%s/%s.sce_sys",base,d->dir->data);
    struct stat st;
    if (stat(host,&st)) return ERR_NOT_FOUND;
    remove_tree(host);
    remove_tree(meta);
    printf("Runtime: save data '%s' deleted\n",d->dir->data);
    return 0;
}
/* SQL-LIKE pattern: % any run, _ one character. */
static int like(const char *s, const char *p) {
    if (!*p) return !*s;
    if (*p=='%') { for (;;++s) { if (like(s,p+1)) return 1; if (!*s) return 0; } }
    return *s && (*p=='_' || *p==*s) && like(s+1,p+1);
}
typedef struct { char name[32]; Param param; } Entry;
static uint32_t sort_key, sort_order;
static int compare(const void *a, const void *b) {
    const Entry *x=a, *y=b;
    int c = sort_key==1 ? (x->param.user_param>y->param.user_param)-(x->param.user_param<y->param.user_param)
          : sort_key==3 ? (x->param.mtime>y->param.mtime)-(x->param.mtime<y->param.mtime)
          : strcmp(x->name,y->name);
    return sort_order ? -c : c;
}
static ABI int32_t save_search(const SearchCond *cond, SearchResult *result) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!cond || !result) return ERR_PARAMETER;
    char base[600];
    root(cond->user,cond->title ? cond->title->data : NULL,base,sizeof(base));
    Entry *entries=NULL; size_t count=0, capacity=0;
    DIR *d=opendir(base);
    for (struct dirent *e; d && (e=readdir(d));) {
        size_t n=strlen(e->d_name);
        if (e->d_name[0]=='.' || n>=32 || (n>8 && !strcmp(e->d_name+n-8,".sce_sys"))) continue;
        if (cond->dir && cond->dir->data[0] && !like(e->d_name,cond->dir->data)) continue;
        if (count==capacity) { capacity=capacity ? capacity*2 : 16; entries=realloc(entries,capacity*sizeof(*entries)); }
        snprintf(entries[count].name,32,"%s",e->d_name);
        char meta[680]; snprintf(meta,sizeof(meta),"%s/%s.sce_sys",base,e->d_name);
        read_param(meta,&entries[count].param);
        ++count;
    }
    if (d) closedir(d);
    sort_key=cond->key; sort_order=cond->order;
    if (count) qsort(entries,count,sizeof(*entries),compare);
    result->hits=(uint32_t)count;
    uint32_t set=count<result->names_capacity ? (uint32_t)count : result->names_capacity;
    for (uint32_t i=0;i<set;++i) {
        if (result->names) memcpy(result->names[i].data,entries[i].name,32);
        if (result->params) result->params[i]=entries[i].param;
        if (result->infos) { memset(&result->infos[i],0,sizeof(SearchInfo)); result->infos[i].blocks=32768; result->infos[i].free_blocks=16384; }
    }
    result->set_count=set;
    free(entries);
    return 0;
}
/* SaveDataMemory: one fixed-size blob per user/title. */
static ABI int32_t memory_setup(int32_t user, uint64_t size, const Param *param) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!size) return ERR_PARAMETER;
    char base[600], dir[640];
    root(user,NULL,base,sizeof(base));
    snprintf(dir,sizeof(dir),"%s.memory",base);
    if (make_dirs(dir)) return ERR_INTERNAL;
    pthread_mutex_lock(&lock);
    memory_user=user;
    snprintf(memory_path,sizeof(memory_path),"%s/memory.dat",dir);
    FILE *f=fopen(memory_path,"r+b");
    if (!f) f=fopen(memory_path,"w+b");
    int32_t r=ERR_INTERNAL;
    if (f) {
        fseek(f,0,SEEK_END);
        if ((uint64_t)ftell(f)<size && ftruncate(fileno(f),(off_t)size)) goto done;
        memory_size=size; r=0;
    done:
        fclose(f);
    }
    if (!r && param) write_param(dir,param);
    pthread_mutex_unlock(&lock);
    if (!r) printf("Runtime: save data memory ready (%llu bytes)\n",(unsigned long long)size);
    return r;
}
static int32_t memory_io(void *buffer, uint64_t size, int64_t offset, int write) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (!buffer || offset<0) return ERR_PARAMETER;
    pthread_mutex_lock(&lock);
    if (!memory_size) { pthread_mutex_unlock(&lock); return ERR_MEMORY_NOT_READY; }
    if ((uint64_t)offset+size>memory_size) { pthread_mutex_unlock(&lock); return ERR_PARAMETER; }
    FILE *f=fopen(memory_path,"r+b");
    int32_t r=ERR_INTERNAL;
    if (f && !fseek(f,offset,SEEK_SET) &&
        (write ? fwrite(buffer,1,size,f) : fread(buffer,1,size,f))==size) r=0;
    if (f) fclose(f);
    if (!r && write) ++memory_writes;
    pthread_mutex_unlock(&lock);
    return r;
}
static ABI int32_t memory_get(int32_t user, void *buffer, uint64_t size, int64_t offset) { (void)user; return memory_io(buffer,size,offset,0); }
static ABI int32_t memory_set(int32_t user, void *buffer, uint64_t size, int64_t offset) { (void)user; return memory_io(buffer,size,offset,1); }

static const RuntimeExport exports[]={
    {"sceSaveDataInitialize",save_initialize}, {"sceSaveDataInitialize2",save_initialize},
    {"sceSaveDataInitialize3",save_initialize}, {"sceSaveDataTerminate",save_terminate},
    {"sceSaveDataMount",save_mount}, {"sceSaveDataMount2",save_mount2}, {"sceSaveDataUmount",save_umount}, {"sceSaveDataGetMountInfo",save_get_mount_info},
    {"sceSaveDataSetParam",save_set_param}, {"sceSaveDataSaveIcon",save_icon}, {"sceSaveDataDelete",save_delete},
    {"sceSaveDataDirNameSearch",save_search},
    {"sceSaveDataSetupSaveDataMemory",memory_setup}, {"sceSaveDataGetSaveDataMemory",memory_get},
    {"sceSaveDataSetSaveDataMemory",memory_set},
};
uintptr_t runtime_savedata_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
void runtime_savedata_report(void) { printf("Runtime: save data mounts=%zu, memory writes=%zu\n",mounts_done,memory_writes); }
