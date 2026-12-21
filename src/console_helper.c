// SPDX-License-Identifier: GPL-3.0-or-later
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "lsfg_convert.h"

#define DIR_DEFAULT "/data/ps5-tools/lossless"
#define DLL_MAX (64u * 1024 * 1024)
#define PATH_BYTES 1024
#define LIMIT_MAX_S 600

struct order {
    char id[33];
    char dll[64];
    int model, flow, width, height, half, limit;
};

static const char *g_dir = DIR_DEFAULT;
static struct order g_order;

static int path_of(char *out, const char *id, const char *what)
{
    int n = id[0] ? snprintf(out, PATH_BYTES, "%s/.ps5t-%s-%s.tmp", g_dir, id, what) : snprintf(out, PATH_BYTES, "%s/.ps5t-%s.tmp", g_dir, what);
    return n > 0 && n < PATH_BYTES ? 0 : -1;
}

static int plain(const char *s, const char *extra)
{
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr(extra, *s)))
            return 0;
    return 1;
}

static int read_order(struct order *o)
{
    char path[PATH_BYTES], text[512];
    if (path_of(path, "", "convert") != 0)
        return -1;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0)
        return -1;
    text[n] = 0;
    memset(o, 0, sizeof *o);
    if (sscanf(text, "lsfg-convert 1\nid %32s\ndll %63s\nmodel %d\nflow %d\nsize %d %d\nhalf %d\nlimit %d\n", o->id, o->dll, &o->model, &o->flow,
               &o->width, &o->height, &o->half, &o->limit) != 8)
        return -1;
    return o->id[0] && plain(o->id, "") && o->dll[0] != '.' && plain(o->dll, "-._") && o->model >= LSFGC_31 && o->model <= LSFGC_4_FAST &&
           o->width > 0 && o->height > 0 && o->limit > 0 && o->limit <= LIMIT_MAX_S ? 0 : -1;
}

static int wanted(void)
{
    struct order now;
    return read_order(&now) == 0 && strcmp(now.id, g_order.id) == 0;
}

static int save(const char *path, const void *data, size_t bytes, int flush)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return errno;
    int e = 0;
    for (size_t at = 0; at < bytes && !e;) {
        ssize_t n = write(fd, (const char *)data + at, bytes - at);
        if (n > 0)
            at += (size_t)n;
        else if (n == 0 || errno != EINTR)
            e = n == 0 ? EIO : errno;
    }
    if (!e && flush && fsync(fd) != 0)
        e = errno;
    if (close(fd) != 0 && !e)
        e = errno;
    if (e)
        unlink(path);
    return e;
}

static void report(const char *word, unsigned a, unsigned b)
{
    char path[PATH_BYTES], next[PATH_BYTES], text[64];
    if (!wanted() || path_of(path, g_order.id, "state") != 0 || path_of(next, g_order.id, "next") != 0)
        return;
    int n = snprintf(text, sizeof text, "%s %d %u %u\n", word, (int)getpid(), a, b);
    unlink(next);
    if (save(next, text, (size_t)n, 0) == 0 && rename(next, path) != 0)
        unlink(next);
}

static void progress(void *user, uint32_t done, uint32_t total)
{
    unsigned *last = user;
    const unsigned tenth = total ? done * 10 / total : 0;
    if (tenth == *last)
        return;
    *last = tenth;
    if (!wanted())
        _exit(0);
    report("run", done, total);
}

static void *watchdog(void *arg)
{
    (void)arg;
    for (int i = 0; i < g_order.limit * 10; i++)
        nanosleep(&(struct timespec){0, 100000000L}, NULL);
    _exit(3);
}

static void *read_dll(size_t *bytes)
{
    char path[PATH_BYTES];
    int n = snprintf(path, sizeof path, "%s/%s", g_dir, g_order.dll);
    int fd = n > 0 && n < (int)sizeof path ? open(path, O_RDONLY | O_NOFOLLOW) : -1;
    struct stat st;
    if (fd < 0)
        return NULL;
    char *data = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= DLL_MAX)
        data = malloc((size_t)st.st_size);
    size_t at = 0;
    while (data && at < (size_t)st.st_size) {
        ssize_t r = read(fd, data + at, (size_t)st.st_size - at);
        if (r <= 0) {
            free(data);
            data = NULL;
        } else {
            at += (size_t)r;
        }
    }
    close(fd);
    *bytes = at;
    return data;
}

static void quiet(void)
{
    signal(SIGPIPE, SIG_IGN);
    int fd = open("/dev/null", O_RDWR);
    if (fd < 0)
        return;
    for (int i = 0; i < 3; i++)
        dup2(fd, i);
    if (fd > 2)
        close(fd);
}

int main(int argc, char **argv)
{
    quiet();
    if (argc > 1 && argv[1][0] == '/')
        g_dir = argv[1];
    umask(077);
#ifdef __PROSPERO__
    syscall(SYS_thr_set_name, -1, "lsfg-convert.elf");
#endif
    if (read_order(&g_order) != 0)
        return 2;
    report("run", 0, 0);
    pthread_t dog;
    if (pthread_create(&dog, NULL, watchdog, NULL) != 0) {
        report("memory", 0, 0);
        return 1;
    }
    unsigned last = 0;
    struct lsfgc_request q = {
        .width = (uint32_t)g_order.width, .height = (uint32_t)g_order.height, .flow = (float)g_order.flow / 100.0f,
        .model = (enum lsfgc_model)g_order.model, .half_floats = g_order.half, .progress = progress, .user = &last,
    };
    void *dll = read_dll(&q.dll_bytes);
    q.dll = dll;
    uint8_t *pack = NULL;
    size_t bytes = 0;
    char error[256] = "", path[PATH_BYTES];
    if (!dll || lsfgc_convert(&q, &pack, &bytes, error, sizeof error) != 0) {
        report(dll ? "convert" : "dll", 0, 0);
        _exit(1);
    }
    if (!wanted() || path_of(path, g_order.id, "pack") != 0)
        _exit(0);
    const int e = save(path, pack, bytes, 1);
    if (e)
        report(e == ENOSPC || e == EDQUOT ? "space" : "write", 0, 0);
    else if (wanted())
        report("ok", (unsigned)bytes, 0);
    else
        unlink(path);
    _exit(e != 0);
}
