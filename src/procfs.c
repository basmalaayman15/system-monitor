#include "procfs.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Read a whole (small) file under root into buf. Returns 0 / -1. */
static int slurp(const char *root, const char *rel, char *buf, size_t n)
{
    char path[PATH_MAX];
    int r = snprintf(path, sizeof path, "%s/%s", root, rel);
    if (r < 0 || (size_t)r >= sizeof path)
        return -1;
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t len = fread(buf, 1, n - 1, f);
    int bad = ferror(f);
    fclose(f);
    if (bad)
        return -1;
    buf[len] = '\0';
    return 0;
}

static int parse_cpu_line(const char *line, cpu_times_t *t)
{
    memset(t, 0, sizeof *t);
    /* The steal column is missing on very old kernels, so accept >= 4. */
    int n = sscanf(line, "%llu %llu %llu %llu %llu %llu %llu %llu",
                   &t->user, &t->nice, &t->system, &t->idle,
                   &t->iowait, &t->irq, &t->softirq, &t->steal);
    return n >= 4 ? 0 : -1;
}

int procfs_read_cpu(const char *root, cpu_snapshot_t *out)
{
    static char buf[1 << 17];           /* 128 KiB: room for many cores */
    memset(out, 0, sizeof *out);
    if (slurp(root, "stat", buf, sizeof buf) < 0)
        return -1;

    int have_total = 0, cap = 0;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, "cpu", 3) != 0)
            continue;
        if (line[3] == ' ') {
            if (parse_cpu_line(line + 4, &out->total) == 0)
                have_total = 1;
        } else if (isdigit((unsigned char)line[3])) {
            char *end;
            long idx = strtol(line + 3, &end, 10);
            if (idx < 0 || idx > 4096 || *end != ' ')
                continue;
            cpu_times_t t;
            if (parse_cpu_line(end, &t) < 0)
                continue;
            if (out->ncores >= cap) {
                int ncap = cap ? cap * 2 : 8;
                cpu_times_t *p = realloc(out->cores, (size_t)ncap * sizeof *p);
                if (!p) {
                    procfs_free_cpu(out);
                    return -1;
                }
                out->cores = p;
                cap = ncap;
            }
            out->cores[out->ncores++] = t;
        }
    }
    if (!have_total) {
        procfs_free_cpu(out);
        return -1;
    }
    return 0;
}

int procfs_read_mem(const char *root, mem_info_t *out)
{
    char buf[8192];
    out->total_kb = out->free_kb = out->available_kb = -1;
    out->buffers_kb = out->cached_kb = 0;
    out->swap_total_kb = out->swap_free_kb = 0;
    if (slurp(root, "meminfo", buf, sizeof buf) < 0)
        return -1;

    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char key[64];
        long long v;
        if (sscanf(line, "%63[^:]: %lld", key, &v) != 2)
            continue;
        if (!strcmp(key, "MemTotal"))          out->total_kb = v;
        else if (!strcmp(key, "MemFree"))      out->free_kb = v;
        else if (!strcmp(key, "MemAvailable")) out->available_kb = v;
        else if (!strcmp(key, "Buffers"))      out->buffers_kb = v;
        else if (!strcmp(key, "Cached"))       out->cached_kb = v;
        else if (!strcmp(key, "SwapTotal"))    out->swap_total_kb = v;
        else if (!strcmp(key, "SwapFree"))     out->swap_free_kb = v;
    }
    if (out->total_kb <= 0)
        return -1;
    if (out->free_kb < 0)
        out->free_kb = 0;
    if (out->available_kb < 0)          /* kernels < 3.14 have no MemAvailable */
        out->available_kb = out->free_kb + out->buffers_kb + out->cached_kb;
    if (out->available_kb > out->total_kb)
        out->available_kb = out->total_kb;
    return 0;
}

int procfs_read_load(const char *root, load_info_t *out)
{
    char buf[256];
    if (slurp(root, "loadavg", buf, sizeof buf) < 0)
        return -1;
    if (sscanf(buf, "%lf %lf %lf %d/%d", &out->load1, &out->load5,
               &out->load15, &out->running, &out->total) != 5)
        return -1;
    return 0;
}

int procfs_read_uptime(const char *root, double *seconds)
{
    char buf[128];
    if (slurp(root, "uptime", buf, sizeof buf) < 0)
        return -1;
    return sscanf(buf, "%lf", seconds) == 1 ? 0 : -1;
}

long procfs_page_kb(void)
{
    long p = sysconf(_SC_PAGESIZE);
    return p > 0 ? p / 1024 : 4;
}

/*
 * /proc/<pid>/stat looks like:  "123 (my (odd) name) S 1 ... "
 * The command name may contain spaces and parentheses, so locate the *last*
 * ')' rather than splitting on whitespace.
 */
int procfs_parse_pid_stat(const char *text, proc_info_t *out)
{
    const char *open = strchr(text, '(');
    const char *close = strrchr(text, ')');
    if (!open || !close || close < open)
        return -1;

    memset(out, 0, sizeof *out);
    out->pid = atoi(text);
    size_t len = (size_t)(close - open - 1);
    if (len >= sizeof out->name)
        len = sizeof out->name - 1;
    memcpy(out->name, open + 1, len);
    out->name[len] = '\0';

    unsigned long long ut, st;
    long threads, rss_pages;
    char state;
    int n = sscanf(close + 1,
                   " %c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u"
                   " %llu %llu %*d %*d %*d %*d %ld %*d %*u %*u %ld",
                   &state, &ut, &st, &threads, &rss_pages);
    if (n != 5)
        return -1;
    out->state = state;
    out->ticks = ut + st;
    out->threads = (int)threads;
    out->rss_kb = rss_pages < 0 ? 0 : (long long)rss_pages * procfs_page_kb();
    return 0;
}

static int all_digits(const char *s)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (!isdigit((unsigned char)*s))
            return 0;
    return 1;
}

int procfs_read_procs(const char *root, proc_list_t *out)
{
    memset(out, 0, sizeof *out);
    DIR *d = opendir(root);
    if (!d)
        return -1;

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!all_digits(e->d_name))
            continue;
        char rel[PATH_MAX], buf[4096];
        snprintf(rel, sizeof rel, "%s/stat", e->d_name);
        proc_info_t p;
        /* A process can exit between readdir() and open(): just skip it. */
        if (slurp(root, rel, buf, sizeof buf) < 0)
            continue;
        if (procfs_parse_pid_stat(buf, &p) < 0)
            continue;
        if (out->count >= out->cap) {
            size_t ncap = out->cap ? out->cap * 2 : 256;
            proc_info_t *np = realloc(out->items, ncap * sizeof *np);
            if (!np) {
                closedir(d);
                procfs_free_procs(out);
                return -1;
            }
            out->items = np;
            out->cap = ncap;
        }
        out->items[out->count++] = p;
    }
    closedir(d);
    procfs_sort_by_pid(out);
    return 0;
}

void procfs_free_cpu(cpu_snapshot_t *s)
{
    free(s->cores);
    s->cores = NULL;
    s->ncores = 0;
}

void procfs_free_procs(proc_list_t *l)
{
    free(l->items);
    l->items = NULL;
    l->count = l->cap = 0;
}

unsigned long long procfs_cpu_total(const cpu_times_t *t)
{
    return t->user + t->nice + t->system + t->idle + t->iowait +
           t->irq + t->softirq + t->steal;
}

double procfs_cpu_usage_pct(const cpu_times_t *prev, const cpu_times_t *cur)
{
    unsigned long long pt = procfs_cpu_total(prev), ct = procfs_cpu_total(cur);
    unsigned long long pi = prev->idle + prev->iowait;
    unsigned long long ci = cur->idle + cur->iowait;
    if (ct <= pt || ci < pi)             /* no time passed or counters reset */
        return 0.0;
    double dt = (double)(ct - pt), di = (double)(ci - pi);
    double pct = (dt - di) / dt * 100.0;
    return pct < 0 ? 0 : pct > 100 ? 100 : pct;
}

/* 100% == one fully busy core, like top(1). */
double procfs_proc_cpu_pct(unsigned long long prev_ticks,
                           unsigned long long cur_ticks,
                           unsigned long long total_delta, int ncpu)
{
    if (total_delta == 0 || cur_ticks < prev_ticks)
        return 0.0;
    if (ncpu < 1)
        ncpu = 1;
    return (double)(cur_ticks - prev_ticks) / (double)total_delta * 100.0 * ncpu;
}

static int cmp_pid(const void *a, const void *b)
{
    int x = ((const proc_info_t *)a)->pid, y = ((const proc_info_t *)b)->pid;
    return (x > y) - (x < y);
}

void procfs_sort_by_pid(proc_list_t *l)
{
    if (l->count > 1)
        qsort(l->items, l->count, sizeof *l->items, cmp_pid);
}

const proc_info_t *procfs_find_pid(const proc_list_t *l, int pid)
{
    if (!l->count)
        return NULL;
    proc_info_t key = { .pid = pid };
    return bsearch(&key, l->items, l->count, sizeof *l->items, cmp_pid);
}
