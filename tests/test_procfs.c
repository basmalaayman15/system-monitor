/* Unit tests for the /proc readers and CPU calculations.
 * Usage: test_procfs [fixtures_dir]   (default: tests/fixtures) */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "procfs.h"

static int g_fail, g_run;

#define CHECK(cond) do { g_run++; if (!(cond)) { g_fail++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define NEAR(a, b) CHECK(fabs((a) - (b)) < 0.01)

static char A[512], B[512], BROKEN[512], NONE[512];

static void test_cpu(void)
{
    puts("cpu parsing and usage");
    cpu_snapshot_t a, b;
    CHECK(procfs_read_cpu(A, &a) == 0);
    CHECK(procfs_read_cpu(B, &b) == 0);
    CHECK(a.ncores == 2 && b.ncores == 2);
    CHECK(procfs_cpu_total(&a.total) == 10000);
    NEAR(procfs_cpu_usage_pct(&a.total, &b.total), 60.0);
    NEAR(procfs_cpu_usage_pct(&a.cores[0], &b.cores[0]), 60.0);
    NEAR(procfs_cpu_usage_pct(&a.total, &a.total), 0.0);   /* no time elapsed */
    NEAR(procfs_cpu_usage_pct(&b.total, &a.total), 0.0);   /* counter went back */
    procfs_free_cpu(&a);
    procfs_free_cpu(&b);
}

static void test_mem(void)
{
    puts("meminfo");
    mem_info_t m;
    CHECK(procfs_read_mem(A, &m) == 0);
    CHECK(m.total_kb == 8000000 && m.available_kb == 4000000);
    CHECK(m.swap_total_kb == 2000000 && m.swap_free_kb == 1500000);
}

static void test_load_uptime(void)
{
    puts("loadavg and uptime");
    load_info_t l;
    double up;
    CHECK(procfs_read_load(A, &l) == 0);
    NEAR(l.load1, 0.50);
    CHECK(l.running == 2 && l.total == 100);
    CHECK(procfs_read_uptime(A, &up) == 0);
    NEAR(up, 93784.12);
}

static void test_procs(void)
{
    puts("process list");
    proc_list_t pa, pb;
    CHECK(procfs_read_procs(A, &pa) == 0);
    CHECK(procfs_read_procs(B, &pb) == 0);
    /* 'notapid', pid 99 (no stat) and pid 55 (garbage) must be skipped. */
    CHECK(pa.count == 3);
    const proc_info_t *p = procfs_find_pid(&pb, 42);
    CHECK(p != NULL);
    if (p) {
        CHECK(strcmp(p->name, "my (odd) app") == 0);   /* parens in name */
        CHECK(p->state == 'R' && p->threads == 4);
        CHECK(p->ticks == 230);
        CHECK(p->rss_kb == 2500 * procfs_page_kb());
    }
    CHECK(procfs_find_pid(&pb, 99) == NULL);
    CHECK(procfs_find_pid(&pb, 55) == NULL);
    const proc_info_t *old = procfs_find_pid(&pa, 42);
    CHECK(old && p);
    if (old && p)   /* 80 ticks of 500 on 2 cores = 32% of one core... x2 */
        NEAR(procfs_proc_cpu_pct(old->ticks, p->ticks, 500, 2), 32.0);
    NEAR(procfs_proc_cpu_pct(10, 5, 500, 2), 0.0);     /* ticks went back */
    NEAR(procfs_proc_cpu_pct(0, 10, 0, 2), 0.0);       /* zero delta      */
    procfs_free_procs(&pa);
    procfs_free_procs(&pb);
}

static void test_parse_pid_stat(void)
{
    puts("pid stat parser edge cases");
    proc_info_t p;
    CHECK(procfs_parse_pid_stat("", &p) == -1);
    CHECK(procfs_parse_pid_stat("1 (x", &p) == -1);
    CHECK(procfs_parse_pid_stat("1 ) x (", &p) == -1);
    CHECK(procfs_parse_pid_stat("1 (x) S 1 2", &p) == -1);       /* truncated */
    CHECK(procfs_parse_pid_stat(
        "7 (a b) Z 1 7 7 0 -1 0 0 0 0 0 3 4 0 0 20 0 1 0 1 100 10 0", &p) == 0);
    CHECK(p.pid == 7 && p.state == 'Z' && p.ticks == 7);
    char longname[300] = "9 (";
    memset(longname + 3, 'x', 200);
    strcpy(longname + 203, ") S 1 9 9 0 -1 0 0 0 0 0 1 1 0 0 20 0 1 0 1 100 10 0");
    CHECK(procfs_parse_pid_stat(longname, &p) == 0);
    CHECK(strlen(p.name) == sizeof p.name - 1);                  /* truncated safely */
}

static void test_missing(void)
{
    puts("missing / malformed files");
    cpu_snapshot_t c; mem_info_t m; load_info_t l; double up; proc_list_t pl;
    CHECK(procfs_read_cpu(BROKEN, &c) == -1);
    CHECK(procfs_read_mem(BROKEN, &m) == -1);
    CHECK(procfs_read_load(BROKEN, &l) == -1);       /* garbage content */
    CHECK(procfs_read_uptime(BROKEN, &up) == -1);
    CHECK(procfs_read_procs(BROKEN, &pl) == 0 && pl.count == 1);
    procfs_free_procs(&pl);
    CHECK(procfs_read_cpu(NONE, &c) == -1);
    CHECK(procfs_read_procs(NONE, &pl) == -1);
}

int main(int argc, char **argv)
{
    const char *fx = argc > 1 ? argv[1] : "tests/fixtures";
    snprintf(A, sizeof A, "%s/proc_a", fx);
    snprintf(B, sizeof B, "%s/proc_b", fx);
    snprintf(BROKEN, sizeof BROKEN, "%s/proc_broken", fx);
    snprintf(NONE, sizeof NONE, "%s/does_not_exist", fx);

    test_cpu();
    test_mem();
    test_load_uptime();
    test_procs();
    test_parse_pid_stat();
    test_missing();

    printf("\n%d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
