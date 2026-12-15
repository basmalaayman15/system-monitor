/*
 * procfs.h - Safe readers for the Linux /proc filesystem.
 *
 * Every reader takes a "root" directory (normally "/proc") so the same code
 * can be tested against fixture directories. Readers return 0 on success and
 * -1 when the data is missing or malformed; they never abort the program.
 */
#ifndef PROCFS_H
#define PROCFS_H

#include <stddef.h>

typedef struct {
    unsigned long long user, nice, system, idle, iowait, irq, softirq, steal;
} cpu_times_t;

typedef struct {
    cpu_times_t total;      /* aggregate "cpu" line            */
    cpu_times_t *cores;     /* per-core "cpuN" lines (heap)    */
    int ncores;
} cpu_snapshot_t;

typedef struct {
    long long total_kb, free_kb, available_kb, buffers_kb, cached_kb;
    long long swap_total_kb, swap_free_kb;
} mem_info_t;

typedef struct {
    double load1, load5, load15;
    int running, total;
} load_info_t;

typedef struct {
    int pid;
    char name[64];
    char state;
    int threads;
    unsigned long long ticks;   /* utime + stime, in clock ticks */
    long long rss_kb;
} proc_info_t;

typedef struct {
    proc_info_t *items;
    size_t count, cap;
} proc_list_t;

/* Readers ------------------------------------------------------------ */
int  procfs_read_cpu(const char *root, cpu_snapshot_t *out);
int  procfs_read_mem(const char *root, mem_info_t *out);
int  procfs_read_load(const char *root, load_info_t *out);
int  procfs_read_uptime(const char *root, double *seconds);
int  procfs_read_procs(const char *root, proc_list_t *out);

/* Parsers (exposed for unit tests) ------------------------------------ */
int  procfs_parse_pid_stat(const char *text, proc_info_t *out);

/* Cleanup -------------------------------------------------------------- */
void procfs_free_cpu(cpu_snapshot_t *s);
void procfs_free_procs(proc_list_t *l);

/* Calculations ----------------------------------------------------------- */
unsigned long long procfs_cpu_total(const cpu_times_t *t);
double procfs_cpu_usage_pct(const cpu_times_t *prev, const cpu_times_t *cur);
double procfs_proc_cpu_pct(unsigned long long prev_ticks,
                           unsigned long long cur_ticks,
                           unsigned long long total_delta, int ncpu);
const proc_info_t *procfs_find_pid(const proc_list_t *l, int pid);
void procfs_sort_by_pid(proc_list_t *l);
long procfs_page_kb(void);

#endif
