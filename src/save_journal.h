/* The save journal: before the first change to a file during a read-write mount, src/runtime_savedata.c copies it to
 * <meta>/.dcp-journal (or records that it did not exist); unmounting commits by removing the index first. A journal
 * found later means the process stopped mid-save: recovery puts every recorded file back. The launcher's Saves page
 * recovers through the same functions before it reads or replaces a save. */
#ifndef DCP_SAVE_JOURNAL_H
#define DCP_SAVE_JOURNAL_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#endif

#define SAVE_JOURNAL_DIR ".dcp-journal"

static inline uint32_t save_journal_hash(const char *name) {
    uint32_t hash = 2166136261u;
    for (const char *p = name; *p; ++p) hash = (hash ^ (unsigned char)*p) * 16777619u;
    return hash;
}

static inline int save_journal_sync_close(FILE *f) {
    int bad = fflush(f) != 0;
#ifdef _WIN32
    if (!bad && _commit(_fileno(f))) bad = 1;
#else
    if (!bad && fsync(fileno(f))) bad = 1;
#endif
    return fclose(f) || bad ? -1 : 0;
}

static inline void save_journal_sync_dir(const char *path) {
#ifndef _WIN32
    int d = open(path, O_RDONLY | O_DIRECTORY);
    if (d >= 0) {
        fsync(d);
        close(d);
    }
#else
    (void)path;
#endif
}

static inline int save_journal_copy(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (!in) return -1;
    FILE *out = fopen(to, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    char buffer[65536];
    int bad = 0;
    for (size_t n; (n = fread(buffer, 1, sizeof(buffer), in)) > 0;)
        if (fwrite(buffer, 1, n, out) != n) {
            bad = 1;
            break;
        }
    if (ferror(in)) bad = 1;
    fclose(in);
    return save_journal_sync_close(out) || bad ? -1 : 0;
}

static inline int save_journal_replace(const char *from, const char *to) {
#ifdef _WIN32
    remove(to);
#endif
    return rename(from, to);
}

static inline void save_journal_dir(const char *meta, char *out, size_t size) {
    snprintf(out, size, "%s/" SAVE_JOURNAL_DIR, meta);
}

static inline int save_journal_pending(const char *meta) {
    char dir[760];
    struct stat st;
    save_journal_dir(meta, dir, sizeof(dir));
    return !stat(dir, &st);
}

/* The commit: the index goes first, so a stop part way through leaves backups no recovery reads. */
static inline void save_journal_clear(const char *meta) {
    char dir[760], index[790];
    save_journal_dir(meta, dir, sizeof(dir));
    snprintf(index, sizeof(index), "%s/index", dir);
    if (!unlink(index)) save_journal_sync_dir(dir);
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[1100];
        snprintf(child, sizeof(child), "%s/%s", dir, e->d_name);
        unlink(child);
    }
    if (d) closedir(d);
    rmdir(dir);
}

/* Before the first change to `path` (`relative` to the save directory) during a mount; the journal directory must
 * exist. 0 once recorded and synced, -1 when it could not be. */
static inline int save_journal_record(const char *meta, const char *path, const char *relative) {
    char dir[760], index[790], backup[790];
    save_journal_dir(meta, dir, sizeof(dir));
    struct stat st;
    const int present = !stat(path, &st);
    if (present && S_ISDIR(st.st_mode)) return 0;
    const uint32_t hash = save_journal_hash(relative);
    snprintf(backup, sizeof(backup), "%s/%08x.bak", dir, (unsigned)hash);
    if (present && save_journal_copy(path, backup)) return -1;
    snprintf(index, sizeof(index), "%s/index", dir);
    FILE *f = fopen(index, "ab");
    if (!f) return -1;
    fprintf(f, "%c %08x %s\n", present ? 'b' : 'n', (unsigned)hash, relative);
    if (save_journal_sync_close(f)) return -1;
    save_journal_sync_dir(dir);
    return 0;
}

/* Puts back every file a stopped save changed, then clears the journal; it is kept when a file cannot be restored.
 * A line without its newline was cut short while being written (the change it announced never started); a line that
 * names a path outside the save or does not match its hash is never followed. -1 when nothing was pending (a commit
 * stopped after its index went is finished here), otherwise the number of files that could not be restored. */
static inline int save_journal_recover(const char *host, const char *meta, int *restored_out) {
    char dir[760], index[790];
    save_journal_dir(meta, dir, sizeof(dir));
    snprintf(index, sizeof(index), "%s/index", dir);
    if (restored_out) *restored_out = 0;
    FILE *f = fopen(index, "rb");
    if (!f) {
        if (save_journal_pending(meta)) save_journal_clear(meta);
        return -1;
    }
    char line[800], relative[700];
    int restored = 0, failed = 0;
    while (fgets(line, sizeof(line), f)) {
        const size_t length = strlen(line);
        if (!length || line[length - 1] != '\n') continue;
        char kind;
        unsigned hash;
        if (sscanf(line, "%c %8x %699[^\n]", &kind, &hash, relative) != 3 || (kind != 'b' && kind != 'n') ||
            relative[0] == '/' || strstr(relative, "..") || save_journal_hash(relative) != hash)
            continue;
        char target[1500], backup[790], temporary[1520];
        snprintf(target, sizeof(target), "%s/%s", host, relative);
        if (kind == 'n') {
            if (!remove(target) || errno == ENOENT || !rmdir(target)) ++restored;
            else ++failed;
            continue;
        }
        snprintf(backup, sizeof(backup), "%s/%08x.bak", dir, hash);
        snprintf(temporary, sizeof(temporary), "%s.dcp-restore", target);
        if (save_journal_copy(backup, temporary) || save_journal_replace(temporary, target)) {
            unlink(temporary);
            ++failed;
        } else {
            ++restored;
        }
    }
    fclose(f);
    if (!failed) save_journal_clear(meta);
    if (restored_out) *restored_out = restored;
    return failed;
}

#endif
