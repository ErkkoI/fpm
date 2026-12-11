#include <sys/stat.h>
#if !defined(_WIN32) && !defined(__MINGW64__)
#include <dirent.h>
#endif
#include <stdint.h>

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
#endif

#ifdef _WIN32
/* PROC_THREAD_ATTRIBUTE_HANDLE_LIST needs Vista or later. */
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

#if defined(__APPLE__) && !defined(__aarch64__) && !defined(__ppc__) && !defined(__i386__)
DIR * opendir$INODE64( const char * dirName );
struct dirent * readdir$INODE64( DIR * dir );
#define opendir opendir$INODE64
#define readdir readdir$INODE64
#endif

int c_is_dir(const char *path)
{
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat m;
    int r = stat(path, &m);
    return r == 0 && S_ISDIR(m.st_mode);
#endif
}

int c_mkdir_p(const char *path)
{
#ifdef _WIN32
    return -1;
#else
    char *tmp;
    char *p;
    size_t len;
    int result;
    struct stat m;

    if (path == NULL || path[0] == '\0') {
        return -1;
    }

    len = strlen(path);
    tmp = malloc(len + 1);
    if (tmp == NULL) {
        return -1;
    }
    memcpy(tmp, path, len + 1);

    for (p = tmp + 1; *p != '\0'; ++p) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (mkdir(tmp, 0777) != 0 && errno != EEXIST) {
            free(tmp);
            return -1;
        }
        *p = '/';
    }

    result = mkdir(tmp, 0777);
    free(tmp);
    if (result != 0 && errno != EEXIST) {
        return -1;
    }

    return stat(path, &m) == 0 && S_ISDIR(m.st_mode) ? 0 : -1;
#endif
}

const char *get_d_name(void *d)
{
#ifdef _WIN32
    return ((WIN32_FIND_DATAA *)d)->cFileName;
#else
    return (const char *) ((struct dirent *)d)->d_name;
#endif
}

#ifdef _WIN32
typedef struct {
    HANDLE handle;
    WIN32_FIND_DATAA data;
    int first;
} win_dir_t;
#endif

void *c_opendir(const char *dirname)
{
#ifdef _WIN32
    size_t len;
    char *pattern;
    win_dir_t *d;

    if (dirname == NULL || dirname[0] == '\0') return NULL;
    len = strlen(dirname);
    pattern = (char *)malloc(len + 3);
    if (pattern == NULL) return NULL;
    memcpy(pattern, dirname, len);
    // FindFirstFileA needs * to return directory contents
    if (dirname[len - 1] == '\\' || dirname[len - 1] == '/') {
        pattern[len] = '*';
        pattern[len + 1] = '\0';
    } else {
        pattern[len] = '\\';
        pattern[len + 1] = '*';
        pattern[len + 2] = '\0';
    }
    d = (win_dir_t *)malloc(sizeof(win_dir_t));
    if (d == NULL) { free(pattern); return NULL; }
    d->handle = FindFirstFileA(pattern, &d->data);
    free(pattern);
    if (d->handle == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            d->first = 0; /* empty directory (e.g. drive root) */
            return d;
        }
        free(d);
        return NULL;
    }
    d->first = 1;
    return d;
#else
    return opendir(dirname);
#endif
}

void *c_readdir(void *dirp)
{
#ifdef _WIN32
    win_dir_t* d = (win_dir_t *)dirp;
    if (d == NULL || d->handle == INVALID_HANDLE_VALUE) return NULL;
    // Data for the first entry is already in the struct
    if (d->first){
        d->first = 0;
        return &d->data;
    }
    return FindNextFileA(d->handle, &d->data) ? &d->data : NULL;
#else
    return readdir((DIR *)dirp);
#endif
}

int c_closedir(void *dirp)
{
#ifdef _WIN32
    win_dir_t *d = (win_dir_t *)dirp;
    int r = 0;
    if (d == NULL) return -1;
    if (d->handle != INVALID_HANDLE_VALUE) {
        r = FindClose(d->handle) ? 0 : -1;
    }
    free(d);
    return r;
#else
    return closedir((DIR *)dirp);
#endif
}

#ifdef _WIN32
/* Quote one argv token using the CommandLineToArgvW rules so that
   CreateProcess reconstructs the exact token. Caller frees the result. */
static char *win_quote_arg(const char *arg)
{
    size_t len = strlen(arg);
    size_t i;
    int needs = (len == 0);
    char *out;
    char *q;

    for (i = 0; i < len; ++i) {
        char c = arg[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '"') {
            needs = 1;
            break;
        }
    }

    if (!needs) {
        out = (char *)malloc(len + 1);
        if (out) memcpy(out, arg, len + 1);
        return out;
    }

    out = (char *)malloc(2 * len + 3);
    if (!out) return NULL;
    q = out;
    *q++ = '"';
    for (i = 0; i < len;) {
        size_t nbs = 0;
        size_t k;
        while (i < len && arg[i] == '\\') { ++nbs; ++i; }
        if (i == len) {
            for (k = 0; k < 2 * nbs; ++k) *q++ = '\\';
            break;
        } else if (arg[i] == '"') {
            for (k = 0; k < 2 * nbs + 1; ++k) *q++ = '\\';
            *q++ = '"';
            ++i;
        } else {
            for (k = 0; k < nbs; ++k) *q++ = '\\';
            *q++ = arg[i++];
        }
    }
    *q++ = '"';
    *q = '\0';
    return out;
}
#endif

int c_run_argv(const char *joined, int argc, const char *redirect)
{
#ifdef _WIN32
    const char *p = joined;
    int i;
    int use_redirect = redirect != NULL && redirect[0] != '\0';
    const char **argv = NULL;
    char *cmd = NULL;
    size_t cap = 1, n = 0;
    char apppath[MAX_PATH];
    char *appname = NULL;
    DWORD found;
    HANDLE hout = INVALID_HANDLE_VALUE;
    HANDLE hin = NULL;
    HANDLE stdin_handle;
    HANDLE inherit[2];
    DWORD ninherit = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = NULL;
    SIZE_T attrs_size = 0;
    DWORD flags = 0;
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOEXA si;
    PROCESS_INFORMATION pi;
    BOOL ok;
    int result;

    if (argc < 1) return 0;

    argv = (const char **)calloc((size_t)argc + 1, sizeof(char *));
    if (argv == NULL) return -1;
    for (i = 0; i < argc; ++i) {
        argv[i] = p;
        p += strlen(p) + 1;
    }

    /* Reassemble a properly quoted command line for CreateProcess. */
    cmd = (char *)malloc(cap);
    if (cmd == NULL) { free((void *)argv); return -1; }
    cmd[0] = '\0';
    for (i = 0; i < argc; ++i) {
        char *qa = win_quote_arg(argv[i]);
        size_t ql;
        size_t need;
        if (qa == NULL) { free(cmd); free((void *)argv); return -1; }
        ql = strlen(qa);
        need = n + ql + 2;
        if (need > cap) {
            char *t;
            cap = need * 2;
            t = (char *)realloc(cmd, cap);
            if (t == NULL) { free(qa); free(cmd); free((void *)argv); return -1; }
            cmd = t;
        }
        if (i > 0) cmd[n++] = ' ';
        memcpy(cmd + n, qa, ql);
        n += ql;
        cmd[n] = '\0';
        free(qa);
    }

    /* Resolve the program through PATH with a default .exe extension. */
    found = SearchPathA(NULL, argv[0], ".exe", MAX_PATH, apppath, NULL);
    if (found > 0 && found < MAX_PATH) appname = apppath;

    ZeroMemory(&si, sizeof(si));
    si.StartupInfo.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    /* Only override the child's std handles when redirecting. Setting
       STARTF_USESTDHANDLES with the (often non-inheritable) console handles
       can strip the child's console, so leave them alone otherwise and let
       the child inherit the parent console normally. */
    if (use_redirect) {
        ZeroMemory(&sa, sizeof(sa));
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        hout = CreateFileA(redirect, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hout == INVALID_HANDLE_VALUE) { free(cmd); free((void *)argv); return -1; }
        inherit[ninherit++] = hout;
        /* The handle list only accepts inheritable handles, so pass the child
           an inheritable duplicate of stdin, or none if there is no stdin or
           duplication fails. INVALID_HANDLE_VALUE is also the current-process
           pseudo-handle, so it must not be duplicated. */
        stdin_handle = GetStdHandle(STD_INPUT_HANDLE);
        if (stdin_handle != NULL && stdin_handle != INVALID_HANDLE_VALUE &&
            DuplicateHandle(GetCurrentProcess(), stdin_handle,
                            GetCurrentProcess(), &hin, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
            inherit[ninherit++] = hin;
        } else {
            hin = NULL;
        }
        si.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = hin;
        si.StartupInfo.hStdOutput = hout;
        si.StartupInfo.hStdError = hout;

        /* Parallel builds hold several inheritable redirect handles at once;
           restrict inheritance to this child's own handles. */
        InitializeProcThreadAttributeList(NULL, 1, 0, &attrs_size);
        attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0, attrs_size);
        if (attrs == NULL || !InitializeProcThreadAttributeList(attrs, 1, 0, &attrs_size)) {
            if (attrs != NULL) HeapFree(GetProcessHeap(), 0, attrs);
            attrs = NULL;
        } else if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                              inherit, ninherit * sizeof(HANDLE), NULL, NULL)) {
            DeleteProcThreadAttributeList(attrs);
            HeapFree(GetProcessHeap(), 0, attrs);
            attrs = NULL;
        }
        if (attrs == NULL) {
            if (hin != NULL) CloseHandle(hin);
            CloseHandle(hout);
            free(cmd);
            free((void *)argv);
            return -1;
        }
        si.lpAttributeList = attrs;
        flags = EXTENDED_STARTUPINFO_PRESENT;
    }

    ok = CreateProcessA(appname, cmd, NULL, NULL, use_redirect, flags, NULL, NULL,
                        &si.StartupInfo, &pi);
    if (!ok) {
        result = -1;
    } else {
        DWORD code = 1;
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        /* Keep a real (possibly high-bit) exit code positive so the caller
           does not mistake it for the stat < 0 spawn-failure sentinel. */
        result = (code > 0x7fffffff) ? 1 : (int)code;
    }

    if (attrs != NULL) {
        DeleteProcThreadAttributeList(attrs);
        HeapFree(GetProcessHeap(), 0, attrs);
    }
    if (hin != NULL) CloseHandle(hin);
    if (hout != INVALID_HANDLE_VALUE) CloseHandle(hout);
    free(cmd);
    free((void *)argv);
    return result;
#else
    char **argv = NULL;
    const char *p = joined;
    pid_t pid;
    int spawn_status;
    int wait_status;
    int i;
    int use_redirect = redirect != NULL && redirect[0] != '\0';
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_t *actions_ptr = NULL;

    if (argc < 1) {
        return 0;
    }

    argv = calloc((size_t)argc + 1, sizeof(char *));
    if (argv == NULL) {
        return -1;
    }

    for (i = 0; i < argc; ++i) {
        argv[i] = (char *)p;
        p += strlen(p) + 1;
    }

    if (use_redirect) {
        if (posix_spawn_file_actions_init(&actions) != 0) {
            free(argv);
            return -1;
        }
        actions_ptr = &actions;
        if (posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, redirect,
                                             O_WRONLY | O_CREAT | O_TRUNC, 0666) != 0 ||
            posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) != 0) {
            posix_spawn_file_actions_destroy(&actions);
            free(argv);
            return -1;
        }
    }

    spawn_status = posix_spawnp(&pid, argv[0], actions_ptr, NULL, argv, environ);
    if (use_redirect) {
        posix_spawn_file_actions_destroy(&actions);
    }
    free(argv);

    /* posix_spawnp reports a failed spawn as a positive errno, which the
       caller would take for an exit code; -1 lets it fall back to the shell. */
    if (spawn_status != 0) {
        return -1;
    }

    do {
        spawn_status = waitpid(pid, &wait_status, 0);
    } while (spawn_status < 0 && errno == EINTR);

    if (spawn_status < 0) {
        return -1;
    }

    if (WIFEXITED(wait_status)) {
        return WEXITSTATUS(wait_status);
    }
    if (WIFSIGNALED(wait_status)) {
        return 128 + WTERMSIG(wait_status);
    }
    return -1;
#endif
}

/* Take an exclusive lock on the file at path, creating it if needed, and
   return its descriptor (its HANDLE on Windows). If another process holds the
   lock, wait for it when wait != 0, else return -2 at once. Return -1 on any
   other error. The lock lasts until c_unlock_file, or until the process exits. */
intptr_t c_lock_file(const char *path, int wait)
{
#ifdef _WIN32
    OVERLAPPED ov = {0};
    DWORD flags = LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY);
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    if (!LockFileEx(h, flags, 0, 1, 0, &ov)) {
        DWORD err = GetLastError();
        CloseHandle(h);
        return err == ERROR_LOCK_VIOLATION ? -2 : -1;
    }
    return (intptr_t)h;
#else
    /* O_CLOEXEC: a child that outlives fpm, such as a compiler server, must
       not inherit the descriptor and keep holding the lock. */
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0666);

    if (fd < 0) {
        return -1;
    }
    while (flock(fd, LOCK_EX | (wait ? 0 : LOCK_NB)) != 0) {
        int busy = errno == EWOULDBLOCK;
        if (errno == EINTR) {
            continue;
        }
        close(fd);
        return busy ? -2 : -1;
    }
    return fd;
#endif
}

/* Release a lock taken by c_lock_file. */
void c_unlock_file(intptr_t fd)
{
#ifdef _WIN32
    OVERLAPPED ov = {0};
    UnlockFileEx((HANDLE)fd, 0, 1, 0, &ov);
    CloseHandle((HANDLE)fd);
#else
    close((int)fd);
#endif
}

#ifdef _WIN32
typedef struct {
    char *name;
    int is_func;
} coff_export_t;

static int coff_skip_symbol(const char *s)
{
    if (s == NULL || s[0] == '\0') return 1;
    if (s[0] == '.' || s[0] == '@' || s[0] == '$') return 1;
    if (strncmp(s, "__imp_", 6) == 0) return 1;
    if (strncmp(s, "__real@", 7) == 0) return 1;
    if (strncmp(s, "__xmm@", 6) == 0) return 1;
    if (strncmp(s, "__ymm@", 6) == 0) return 1;
    if (strncmp(s, "__zmm@", 6) == 0) return 1;
    if (strncmp(s, "__local_stdio_", 14) == 0) return 1;
    if (strncmp(s, "__security_", 11) == 0) return 1;
    if (strncmp(s, "__GSHandler", 11) == 0) return 1;
    if (strncmp(s, "__acrt_", 7) == 0) return 1;
    if (strncmp(s, "__vcrt_", 7) == 0) return 1;
    if (strncmp(s, "??_", 3) == 0) return 1;
    if (strncmp(s, "?_", 2) == 0) return 1;
    if (strncmp(s, "_CRT_", 5) == 0) return 1;
    if (strcmp(s, "_fltused") == 0) return 1;
    if (strcmp(s, "DllMain") == 0 || strcmp(s, "_DllMainCRTStartup") == 0) return 1;
    return 0;
}

static int coff_add_export(coff_export_t **list, size_t *count, size_t *cap,
                           const char *name, int is_func)
{
    size_t i;
    char *dup;
    size_t len;

    if (coff_skip_symbol(name)) return 0;
    for (i = 0; i < *count; ++i) {
        if (strcmp((*list)[i].name, name) == 0) {
            if (is_func) (*list)[i].is_func = 1;
            return 0;
        }
    }
    if (*count == *cap) {
        size_t ncap = (*cap == 0) ? 64 : (*cap * 2);
        coff_export_t *nlist = (coff_export_t *)realloc(*list, ncap * sizeof(coff_export_t));
        if (nlist == NULL) return -1;
        *list = nlist;
        *cap = ncap;
    }
    len = strlen(name);
    dup = (char *)malloc(len + 1);
    if (dup == NULL) return -1;
    memcpy(dup, name, len + 1);
    (*list)[*count].name = dup;
    (*list)[*count].is_func = is_func;
    (*count)++;
    return 0;
}

static int coff_scan_object(const char *obj_path, coff_export_t **list, size_t *count, size_t *cap)
{
    FILE *fp;
    long flen;
    size_t fsize;
    unsigned char *buf;
    int is_bigobj = 0;
    size_t sec_off = 0, num_secs = 0;
    size_t sym_off = 0, num_syms = 0, sym_size = 0;
    size_t strtab_off = 0, strtab_size = 0;
    size_t i;

    fp = fopen(obj_path, "rb");
    if (fp == NULL) return 0;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 0; }
    flen = ftell(fp);
    if (flen <= 0 || fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 0; }
    fsize = (size_t)flen;
    buf = (unsigned char *)malloc(fsize);
    if (buf == NULL) { fclose(fp); return -1; }
    if (fread(buf, 1, fsize, fp) != fsize) { free(buf); fclose(fp); return 0; }
    fclose(fp);

    if (fsize >= sizeof(ANON_OBJECT_HEADER_BIGOBJ)) {
        ANON_OBJECT_HEADER_BIGOBJ big;
        memcpy(&big, buf, sizeof(big));
        if (big.Sig1 == 0 && big.Sig2 == 0xFFFF && big.Version >= 2) {
            is_bigobj = 1;
            sec_off = sizeof(ANON_OBJECT_HEADER_BIGOBJ);
            num_secs = (size_t)big.NumberOfSections;
            sym_off = (size_t)big.PointerToSymbolTable;
            num_syms = (size_t)big.NumberOfSymbols;
            sym_size = sizeof(IMAGE_SYMBOL_EX);
        }
    }
    if (!is_bigobj && fsize >= sizeof(IMAGE_FILE_HEADER)) {
        IMAGE_FILE_HEADER hdr;
        memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.Machine != 0) {
            sec_off = sizeof(IMAGE_FILE_HEADER) + (size_t)hdr.SizeOfOptionalHeader;
            num_secs = (size_t)hdr.NumberOfSections;
            sym_off = (size_t)hdr.PointerToSymbolTable;
            num_syms = (size_t)hdr.NumberOfSymbols;
            sym_size = sizeof(IMAGE_SYMBOL);
        }
    }

    if (sym_off == 0 || num_syms == 0 || sym_size == 0 ||
        sym_off > fsize || num_syms > (fsize - sym_off) / sym_size ||
        sec_off > fsize || num_secs > (fsize - sec_off) / sizeof(IMAGE_SECTION_HEADER)) {
        free(buf);
        return 0;
    }

    strtab_off = sym_off + num_syms * sym_size;
    if (strtab_off + 4 <= fsize) {
        DWORD st_sz = 0;
        memcpy(&st_sz, buf + strtab_off, 4);
        strtab_size = (size_t)st_sz;
        if (strtab_off + strtab_size > fsize) strtab_size = fsize - strtab_off;
    }

    for (i = 0; i < num_syms; ++i) {
        int32_t sec_num = 0;
        uint16_t sym_type = 0;
        uint8_t storage = 0;
        uint8_t naux = 0;
        uint32_t name_short = 0, name_long = 0;
        char short_buf[9];
        const char *sym_name = NULL;

        if (is_bigobj) {
            IMAGE_SYMBOL_EX s;
            memcpy(&s, buf + sym_off + i * sym_size, sizeof(s));
            sec_num = (int32_t)s.SectionNumber;
            sym_type = (uint16_t)s.Type;
            storage = (uint8_t)s.StorageClass;
            naux = (uint8_t)s.NumberOfAuxSymbols;
            name_short = (uint32_t)s.N.Name.Short;
            name_long = (uint32_t)s.N.Name.Long;
            memcpy(short_buf, s.N.ShortName, 8);
        } else {
            IMAGE_SYMBOL s;
            memcpy(&s, buf + sym_off + i * sym_size, sizeof(s));
            sec_num = (int32_t)(int16_t)s.SectionNumber;
            sym_type = (uint16_t)s.Type;
            storage = (uint8_t)s.StorageClass;
            naux = (uint8_t)s.NumberOfAuxSymbols;
            name_short = (uint32_t)s.N.Name.Short;
            name_long = (uint32_t)s.N.Name.Long;
            memcpy(short_buf, s.N.ShortName, 8);
        }
        short_buf[8] = '\0';

        if (storage == IMAGE_SYM_CLASS_EXTERNAL && sec_num > 0 && (size_t)sec_num <= num_secs) {
            IMAGE_SECTION_HEADER sh;
            DWORD skip_mask = IMAGE_SCN_LNK_INFO | IMAGE_SCN_LNK_REMOVE | IMAGE_SCN_MEM_DISCARDABLE;
            memcpy(&sh, buf + sec_off + (size_t)(sec_num - 1) * sizeof(sh), sizeof(sh));
            if ((sh.Characteristics & skip_mask) == 0) {
                int is_func = ((sym_type >> 4) == 2) ||
                              ((sh.Characteristics & (IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE)) != 0);
                if (name_short != 0) {
                    sym_name = short_buf;
                } else if (name_long >= 4 && name_long < strtab_size) {
                    size_t avail = strtab_size - (size_t)name_long;
                    const char *cand = (const char *)(buf + strtab_off + (size_t)name_long);
                    if (memchr(cand, '\0', avail) != NULL) sym_name = cand;
                }
                if (sym_name != NULL) {
                    if (coff_add_export(list, count, cap, sym_name, is_func) != 0) {
                        free(buf);
                        return -1;
                    }
                }
            }
        }
        i += (size_t)naux;
    }

    free(buf);
    return 0;
}
#endif

/* Scan Windows COFF object files and write a module-definition (.def) file
   exporting all defined external symbols. Returns the number of exported
   symbols, or -1 on error. */
int c_write_coff_def(const char *def_path, const char *joined_objs, int nobj)
{
#ifdef _WIN32
    const char *p = joined_objs;
    coff_export_t *list = NULL;
    size_t count = 0, cap = 0, j;
    int i;
    FILE *fp;

    if (def_path == NULL || joined_objs == NULL || nobj <= 0) return 0;

    for (i = 0; i < nobj; ++i) {
        if (coff_scan_object(p, &list, &count, &cap) != 0) {
            for (j = 0; j < count; ++j) free(list[j].name);
            free(list);
            return -1;
        }
        p += strlen(p) + 1;
    }

    if (count == 0) {
        free(list);
        return 0;
    }

    fp = fopen(def_path, "w");
    if (fp == NULL) {
        for (j = 0; j < count; ++j) free(list[j].name);
        free(list);
        return -1;
    }
    fprintf(fp, "EXPORTS\n");
    for (j = 0; j < count; ++j) {
        if (list[j].is_func) {
            fprintf(fp, "    %s\n", list[j].name);
        } else {
            fprintf(fp, "    %s DATA\n", list[j].name);
        }
        free(list[j].name);
    }
    fclose(fp);
    free(list);
    return (int)count;
#else
    (void)def_path;
    (void)joined_objs;
    (void)nobj;
    return 0;
#endif
}
