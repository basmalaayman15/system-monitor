
/*
 * sysmon - a tiny task manager for the terminal.
 *
 * Reads /proc, shows CPU / memory / process information, refreshes
 * periodically and survives missing or malformed files.
 * With --json it emits one JSON object per refresh (used by the GUI).
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "procfs.h"
#include "anomaly.h"

#define VERSION "1.0.0"

typedef enum { SORT_CPU, SORT_MEM, SORT_PID } sort_key_t;

typedef struct {
    double interval;
    long count;
    long top;
    sort_key_t sort;
    int json, cores, clear, color;
    const char *root;
} options_t;

typedef struct {
    proc_info_t p;
    double cpu_pct, mem_pct;
} proc_view_t;

typedef struct {
    int have_cpu, have_mem, have_load, have_uptime, have_procs;
    cpu_snapshot_t cpu;
    mem_info_t mem;
    load_info_t load;
    double uptime;
    proc_list_t procs;
} sample_t;

typedef struct {
    int have_cpu_pct;
    double cpu_pct;
    double *core_pct;
    int ncores;
    proc_view_t *procs;
    size_t nprocs;
    int running, sleeping, stopped, zombie;
} view_t;

static volatile sig_atomic_t g_stop;
static sort_key_t g_sort;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

/* ---------------------------------------------------------------- sampling */

static void sample_take(const char *root, sample_t *s)
{
    memset(s, 0, sizeof *s);
    s->have_cpu = procfs_read_cpu(root, &s->cpu) == 0;
    s->have_mem = procfs_read_mem(root, &s->mem) == 0;
    s->have_load = procfs_read_load(root, &s->load) == 0;
    s->have_uptime = procfs_read_uptime(root, &s->uptime) == 0;
    s->have_procs = procfs_read_procs(root, &s->procs) == 0;
}

static void sample_free(sample_t *s)
{
    procfs_free_cpu(&s->cpu);
    procfs_free_procs(&s->procs);
}

static int cmp_view(const void *a, const void *b)
{
    const proc_view_t *x = a, *y = b;
    double dx = 0, dy = 0;

    if (g_sort == SORT_CPU) {
        dx = x->cpu_pct;
        dy = y->cpu_pct;
    } else if (g_sort == SORT_MEM) {
        dx = (double)x->p.rss_kb;
        dy = (double)y->p.rss_kb;
    } else {
        return (x->p.pid > y->p.pid) - (x->p.pid < y->p.pid);
    }

    if (dx != dy)
        return dx < dy ? 1 : -1;

    return (x->p.pid > y->p.pid) - (x->p.pid < y->p.pid);
}

static int view_build(const options_t *o, const sample_t *prev,
                      const sample_t *cur, view_t *v)
{
    memset(v, 0, sizeof *v);

    unsigned long long total_delta = 0;
    int ncpu = 1;

    if (cur->have_cpu && prev->have_cpu) {
        v->have_cpu_pct = 1;
        v->cpu_pct = procfs_cpu_usage_pct(
            &prev->cpu.total, &cur->cpu.total
        );

        unsigned long long a = procfs_cpu_total(&prev->cpu.total);
        unsigned long long b = procfs_cpu_total(&cur->cpu.total);

        total_delta = b > a ? b - a : 0;
        ncpu = cur->cpu.ncores > 0 ? cur->cpu.ncores : 1;

        if (cur->cpu.ncores == prev->cpu.ncores &&
            cur->cpu.ncores > 0) {

            v->core_pct = calloc(
                (size_t)cur->cpu.ncores,
                sizeof *v->core_pct
            );

            if (!v->core_pct)
                return -1;

            v->ncores = cur->cpu.ncores;

            for (int i = 0; i < v->ncores; i++) {
                v->core_pct[i] = procfs_cpu_usage_pct(
                    &prev->cpu.cores[i],
                    &cur->cpu.cores[i]
                );
            }
        }
    }

    if (cur->have_procs && cur->procs.count) {
        v->procs = calloc(cur->procs.count, sizeof *v->procs);

        if (!v->procs) {
            free(v->core_pct);
            memset(v, 0, sizeof *v);
            return -1;
        }

        for (size_t i = 0; i < cur->procs.count; i++) {
            const proc_info_t *p = &cur->procs.items[i];
            proc_view_t *pv = &v->procs[v->nprocs++];

            pv->p = *p;

            const proc_info_t *old = prev->have_procs
                ? procfs_find_pid(&prev->procs, p->pid)
                : NULL;

            if (old && strcmp(old->name, p->name) == 0 &&
                v->have_cpu_pct) {
                pv->cpu_pct = procfs_proc_cpu_pct(
                    old->ticks, p->ticks, total_delta, ncpu
                );
            }

            if (cur->have_mem && cur->mem.total_kb > 0) {
                pv->mem_pct =
                    (double)p->rss_kb * 100.0 /
                    (double)cur->mem.total_kb;
            }

            switch (p->state) {
            case 'R':
                v->running++;
                break;
            case 'T':
            case 't':
                v->stopped++;
                break;
            case 'Z':
                v->zombie++;
                break;
            default:
                v->sleeping++;
                break;
            }
        }

        g_sort = o->sort;
        qsort(v->procs, v->nprocs, sizeof *v->procs, cmp_view);
    }

    return 0;
}

static void view_free(view_t *v)
{
    free(v->core_pct);
    free(v->procs);
    memset(v, 0, sizeof *v);
}

/* ---------------------------------------------------------------- text UI */

#define C_RESET "\033[0m"
#define C_BOLD  "\033[1m"
#define C_GREEN "\033[32m"
#define C_YEL   "\033[33m"
#define C_RED   "\033[31m"
#define C_CYAN  "\033[36m"

static const char *level_color(double pct)
{
    return pct >= 85 ? C_RED : pct >= 60 ? C_YEL : C_GREEN;
}

static void print_bar(const options_t *o, double pct, int width)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    int fill = (int)lround(pct / 100.0 * width);

    if (o->color)
        fputs(level_color(pct), stdout);

    putchar('[');

    for (int i = 0; i < width; i++)
        putchar(i < fill ? '#' : '.');

    putchar(']');

    if (o->color)
        fputs(C_RESET, stdout);
}

static void human_kb(long long kb, char *out, size_t n)
{
    double v = (double)kb;
    const char *u[] = { "KiB", "MiB", "GiB", "TiB" };
    int i = 0;

    while (v >= 1024.0 && i < 3) {
        v /= 1024.0;
        i++;
    }

    snprintf(out, n, "%.1f %s", v, u[i]);
}

static void fmt_uptime(double s, char *out, size_t n)
{
    long t = (long)s;
    long d = t / 86400;
    long h = t % 86400 / 3600;
    long m = t % 3600 / 60;
    long sec = t % 60;

    if (d)
        snprintf(out, n, "%ldd %02ld:%02ld:%02ld", d, h, m, sec);
    else
        snprintf(out, n, "%02ld:%02ld:%02ld", h, m, sec);
}

static void host_name(char *out, size_t n)
{
    if (gethostname(out, n) != 0)
        snprintf(out, n, "unknown");

    out[n - 1] = '\0';
}

static void print_anomaly(
    const char *name,
    const anomaly_result_t *result
)
{
    if (!result->ready || !result->is_anomaly)
        return;

    if (result->zero_variance) {
        printf("ALERT: Unusual %s usage detected!\n", name);
    } else {
        printf(
            "ALERT: Unusual %s usage detected (Z-score: %.2f)\n",
            name,
            result->z_score
        );
    }
}

static void render_text(
    const options_t *o,
    const sample_t *cur,
    const view_t *v,
    const anomaly_result_t *cpu_anomaly,
    const anomaly_result_t *mem_anomaly
)
{
    char host[128], up[64], a[32], b[32];
    host_name(host, sizeof host);

    if (o->clear)
        fputs("\033[H\033[2J", stdout);

    if (o->color)
        fputs(C_BOLD C_CYAN, stdout);

    printf("sysmon %s", VERSION);

    if (o->color)
        fputs(C_RESET, stdout);

    printf(" - %s", host);

    if (cur->have_uptime) {
        fmt_uptime(cur->uptime, up, sizeof up);
        printf(" - up %s", up);
    } else {
        printf(" - up N/A");
    }

    if (cur->have_load) {
        printf(
            " - load %.2f %.2f %.2f",
            cur->load.load1,
            cur->load.load5,
            cur->load.load15
        );
    }

    putchar('\n');

    if (v->have_cpu_pct) {
        printf("CPU  ");
        print_bar(o, v->cpu_pct, 30);
        printf(" %5.1f%%  (%d cores)\n", v->cpu_pct, cur->cpu.ncores);

        if (o->cores) {
            for (int i = 0; i < v->ncores; i++) {
                printf(" c%-3d", i);
                print_bar(o, v->core_pct[i], 30);
                printf(" %5.1f%%\n", v->core_pct[i]);
            }
        }
    } else {
        printf("CPU  N/A (cannot read stat)\n");
    }

    if (cur->have_mem && cur->mem.total_kb > 0) {
        long long used =
            cur->mem.total_kb - cur->mem.available_kb;

        double pct =
            (double)used * 100.0 / (double)cur->mem.total_kb;

        human_kb(used, a, sizeof a);
        human_kb(cur->mem.total_kb, b, sizeof b);

        printf("MEM  ");
        print_bar(o, pct, 30);
        printf(" %5.1f%%  %s / %s\n", pct, a, b);

        if (cur->mem.swap_total_kb > 0) {
            long long su =
                cur->mem.swap_total_kb - cur->mem.swap_free_kb;

            double sp =
                (double)su * 100.0 /
                (double)cur->mem.swap_total_kb;

            human_kb(su, a, sizeof a);
            human_kb(cur->mem.swap_total_kb, b, sizeof b);

            printf("SWAP ");
            print_bar(o, sp, 30);
            printf(" %5.1f%%  %s / %s\n", sp, a, b);
        }
    } else {
        printf("MEM  N/A (cannot read meminfo)\n");
    }

    /* Anomaly detection alerts */
    print_anomaly("CPU", cpu_anomaly);
    print_anomaly("memory", mem_anomaly);

    if (cur->have_procs) {
        printf(
            "Tasks: %zu total, %d running, %d sleeping, "
            "%d stopped, %d zombie\n",
            v->nprocs, v->running, v->sleeping,
            v->stopped, v->zombie
        );
    } else {
        printf("Tasks: N/A (cannot read process list)\n");
    }

    putchar('\n');

    if (o->color)
        fputs(C_BOLD, stdout);

    printf(
        "%7s %c %4s %6s %6s %10s  %s\n",
        "PID", 'S', "THR", "CPU%", "MEM%", "RSS", "NAME"
    );

    if (o->color)
        fputs(C_RESET, stdout);

    size_t limit = v->nprocs;

    if (o->top > 0 && (size_t)o->top < limit)
        limit = (size_t)o->top;

    for (size_t i = 0; i < limit; i++) {
        const proc_view_t *p = &v->procs[i];

        human_kb(p->p.rss_kb, a, sizeof a);

        printf(
            "%7d %c %4d %6.1f %6.1f %10s  %s\n",
            p->p.pid, p->p.state, p->p.threads,
            p->cpu_pct, p->mem_pct, a, p->p.name
        );
    }

    fflush(stdout);
}

/* ---------------------------------------------------------------- JSON */

static void json_str(const char *s)
{
    putchar('"');

    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;

        if (c == '"' || c == '\\')
            printf("\\%c", c);
        else if (c < 0x20)
            printf("\\u%04x", c);
        else
            putchar(c);
    }

    putchar('"');
}

static void json_num(int ok, double x)
{
    if (ok && isfinite(x))
        printf("%.2f", x);
    else
        fputs("null", stdout);
}

static void json_anomaly(const anomaly_result_t *result)
{
    printf("{\"ready\":%s,\"is_anomaly\":%s,",
           result->ready ? "true" : "false",
           result->is_anomaly ? "true" : "false");

    printf("\"mean\":");
    json_num(result->ready, result->mean);

    printf(",\"stddev\":");
    json_num(result->ready, result->stddev);

    printf(",\"z_score\":");
    json_num(result->ready && !result->zero_variance,
             result->z_score);

    printf(",\"zero_variance\":%s}",
           result->zero_variance ? "true" : "false");
}

static void render_json(
    const options_t *o,
    const sample_t *cur,
    const view_t *v,
    const anomaly_result_t *cpu_anomaly,
    const anomaly_result_t *mem_anomaly
)
{
    char host[128];
    host_name(host, sizeof host);

    printf("{\"timestamp\":%ld,\"host\":", (long)time(NULL));
    json_str(host);

    printf(",\"uptime_sec\":");
    json_num(cur->have_uptime, cur->uptime);

    printf(",\"loadavg\":");

    if (cur->have_load) {
        printf(
            "{\"one\":%.2f,\"five\":%.2f,\"fifteen\":%.2f}",
            cur->load.load1, cur->load.load5, cur->load.load15
        );
    } else {
        fputs("null", stdout);
    }

    printf(",\"cpu\":");

    if (v->have_cpu_pct) {
        printf(
            "{\"percent\":%.2f,\"ncores\":%d,\"cores\":[",
            v->cpu_pct, cur->cpu.ncores
        );

        for (int i = 0; i < v->ncores; i++)
            printf("%s%.2f", i ? "," : "", v->core_pct[i]);

        printf("]}");
    } else {
        fputs("null", stdout);
    }

    printf(",\"memory\":");

    if (cur->have_mem && cur->mem.total_kb > 0) {
        long long used =
            cur->mem.total_kb - cur->mem.available_kb;

        printf(
            "{\"total_kb\":%lld,\"available_kb\":%lld,"
            "\"used_kb\":%lld,\"used_percent\":%.2f}",
            cur->mem.total_kb,
            cur->mem.available_kb,
            used,
            (double)used * 100.0 / (double)cur->mem.total_kb
        );
    } else {
        fputs("null", stdout);
    }

    printf(",\"swap\":");

    if (cur->have_mem && cur->mem.swap_total_kb > 0) {
        long long su =
            cur->mem.swap_total_kb - cur->mem.swap_free_kb;

        printf(
            "{\"total_kb\":%lld,\"used_kb\":%lld,"
            "\"used_percent\":%.2f}",
            cur->mem.swap_total_kb,
            su,
            (double)su * 100.0 /
                (double)cur->mem.swap_total_kb
        );
    } else {
        fputs("null", stdout);
    }

    printf(",\"tasks\":");

    if (cur->have_procs) {
        printf(
            "{\"total\":%zu,\"running\":%d,\"sleeping\":%d,"
            "\"stopped\":%d,\"zombie\":%d}",
            v->nprocs, v->running, v->sleeping,
            v->stopped, v->zombie
        );
    } else {
        fputs("null", stdout);
    }

    printf(",\"processes\":[");

    size_t limit = v->nprocs;

    if (o->top > 0 && (size_t)o->top < limit)
        limit = (size_t)o->top;

    for (size_t i = 0; i < limit; i++) {
        const proc_view_t *p = &v->procs[i];

        printf(
            "%s{\"pid\":%d,\"name\":",
            i ? "," : "", p->p.pid
        );

        json_str(p->p.name);

        printf(
            ",\"state\":\"%c\",\"threads\":%d,"
            "\"cpu_percent\":%.2f,\"mem_percent\":%.2f,"
            "\"rss_kb\":%lld}",
            p->p.state, p->p.threads,
            p->cpu_pct, p->mem_pct, p->p.rss_kb
        );
    }

    /* Anomaly detection results for the GUI */
    printf("],\"anomalies\":{\"cpu\":");
    json_anomaly(cpu_anomaly);

    printf(",\"memory\":");
    json_anomaly(mem_anomaly);

    printf("},\"errors\":[");

    int first = 1;

#define ERR(flag, msg) \
    do { \
        if (!(flag)) { \
            printf("%s\"%s\"", first ? "" : ",", msg); \
            first = 0; \
        } \
    } while (0)

    ERR(cur->have_cpu, "cannot read stat");
    ERR(cur->have_mem, "cannot read meminfo");
    ERR(cur->have_load, "cannot read loadavg");
    ERR(cur->have_uptime, "cannot read uptime");
    ERR(cur->have_procs, "cannot read process list");

#undef ERR

    printf("]}\n");
    fflush(stdout);
}

/* ---------------------------------------------------------------- CLI */

static void usage(FILE *f)
{
    fputs(
        "Usage: sysmon [options]\n"
        "\n"
        "A tiny task manager for the terminal. Reads /proc and shows CPU, memory\n"
        "and process information, refreshing periodically.\n"
        "\n"
        "Options:\n"
        "  -i, --interval SEC   refresh interval in seconds, 0.1-3600 (default 1)\n"
        "  -n, --count N        stop after N refreshes (default: run until Ctrl-C)\n"
        "  -t, --top N          show only the first N processes, 0 = all (default 15)\n"
        "  -s, --sort KEY       cpu | mem | pid (default cpu)\n"
        "  -c, --cores          also show per-core CPU bars\n"
        "      --json           print one JSON object per refresh (for the GUI)\n"
        "      --no-clear       do not clear the screen between refreshes\n"
        "      --no-color       disable ANSI colors (also honours NO_COLOR)\n"
        "      --proc-root DIR  read from DIR instead of /proc (for testing)\n"
        "  -h, --help           show this help\n"
        "  -V, --version        show version\n",
        f
    );
}

static int parse_double(
    const char *s, double lo, double hi, double *out
)
{
    char *end;
    double v = strtod(s, &end);

    if (end == s || *end || !isfinite(v) || v < lo || v > hi)
        return -1;

    *out = v;
    return 0;
}

static int parse_long(
    const char *s, long lo, long hi, long *out
)
{
    char *end;
    long v = strtol(s, &end, 10);

    if (end == s || *end || v < lo || v > hi)
        return -1;

    *out = v;
    return 0;
}

static int parse_args(int argc, char **argv, options_t *o)
{
    static const struct option longopts[] = {
        { "interval", required_argument, 0, 'i' },
        { "count", required_argument, 0, 'n' },
        { "top", required_argument, 0, 't' },
        { "sort", required_argument, 0, 's' },
        { "cores", no_argument, 0, 'c' },
        { "json", no_argument, 0, 'J' },
        { "no-clear", no_argument, 0, 'C' },
        { "no-color", no_argument, 0, 'N' },
        { "proc-root", required_argument, 0, 'R' },
        { "help", no_argument, 0, 'h' },
        { "version", no_argument, 0, 'V' },
        { 0, 0, 0, 0 }
    };

    int c;

    while ((c = getopt_long(
        argc, argv, "i:n:t:s:chV", longopts, NULL
    )) != -1) {
        switch (c) {
        case 'i':
            if (parse_double(optarg, 0.1, 3600, &o->interval) < 0) {
                fprintf(
                    stderr,
                    "sysmon: invalid interval '%s' (expected 0.1-3600)\n",
                    optarg
                );
                return -1;
            }
            break;

        case 'n':
            if (parse_long(optarg, 0, 1000000000L, &o->count) < 0) {
                fprintf(stderr, "sysmon: invalid count '%s'\n", optarg);
                return -1;
            }
            break;

        case 't':
            if (parse_long(optarg, 0, 1000000L, &o->top) < 0) {
                fprintf(stderr, "sysmon: invalid top value '%s'\n", optarg);
                return -1;
            }
            break;

        case 's':
            if (!strcmp(optarg, "cpu"))
                o->sort = SORT_CPU;
            else if (!strcmp(optarg, "mem"))
                o->sort = SORT_MEM;
            else if (!strcmp(optarg, "pid"))
                o->sort = SORT_PID;
            else {
                fprintf(
                    stderr,
                    "sysmon: invalid sort key '%s' (cpu, mem or pid)\n",
                    optarg
                );
                return -1;
            }
            break;

        case 'c':
            o->cores = 1;
            break;
        case 'J':
            o->json = 1;
            break;
        case 'C':
            o->clear = 0;
            break;
        case 'N':
            o->color = 0;
            break;
        case 'R':
            o->root = optarg;
            break;
        case 'h':
            usage(stdout);
            exit(0);
        case 'V':
            printf("sysmon %s\n", VERSION);
            exit(0);
        default:
            usage(stderr);
            return -1;
        }
    }

    if (optind < argc) {
        fprintf(
            stderr,
            "sysmon: unexpected argument '%s'\n",
            argv[optind]
        );
        return -1;
    }

    return 0;
}

static void sleep_interval(double sec)
{
    struct timespec ts;

    ts.tv_sec = (time_t)sec;
    ts.tv_nsec = (long)((sec - (double)ts.tv_sec) * 1e9);

    nanosleep(&ts, NULL);
}

int main(int argc, char **argv)
{
    options_t o = {
        .interval = 1.0,
        .count = 0,
        .top = 15,
        .sort = SORT_CPU,
        .json = 0,
        .cores = 0,
        .clear = 1,
        .color = 1,
        .root = "/proc"
    };

    if (parse_args(argc, argv, &o) < 0)
        return 2;

    struct stat st;

    if (stat(o.root, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(
            stderr,
            "sysmon: cannot access '%s': not a readable directory\n",
            o.root
        );
        return 1;
    }

    int tty = isatty(STDOUT_FILENO);

    if (o.json || !tty)
        o.clear = 0;

    if (!tty || getenv("NO_COLOR") || o.json)
        o.color = 0;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);

    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    /* Initialize CPU and memory anomaly detectors */
    anomaly_detector_t cpu_detector;
    anomaly_detector_t mem_detector;

    anomaly_init(&cpu_detector);
    anomaly_init(&mem_detector);

    sample_t prev, cur;
    sample_take(o.root, &prev);

    int rc = 0;

    for (long n = 0;
         !g_stop && (o.count == 0 || n < o.count);
         n++) {

        sleep_interval(o.interval);

        if (g_stop)
            break;

        sample_take(o.root, &cur);

        view_t v;

        if (view_build(&o, &prev, &cur, &v) < 0) {
            fprintf(stderr, "sysmon: out of memory\n");
            sample_free(&cur);
            rc = 1;
            break;
        }

        /* Calculate CPU and memory anomalies */
        anomaly_result_t cpu_anomaly = {0};
        anomaly_result_t mem_anomaly = {0};

        if (v.have_cpu_pct) {
            anomaly_update(
                &cpu_detector,
                v.cpu_pct,
                &cpu_anomaly
            );
        }

        if (cur.have_mem && cur.mem.total_kb > 0) {
            long long used =
                cur.mem.total_kb - cur.mem.available_kb;

            double mem_pct =
                (double)used * 100.0 /
                (double)cur.mem.total_kb;

            anomaly_update(
                &mem_detector,
                mem_pct,
                &mem_anomaly
            );
        }

        if (o.json) {
            render_json(
                &o, &cur, &v,
                &cpu_anomaly, &mem_anomaly
            );
        } else {
            render_text(
                &o, &cur, &v,
                &cpu_anomaly, &mem_anomaly
            );
        }

        if (ferror(stdout)) {
            view_free(&v);
            sample_free(&cur);
            break;
        }

        view_free(&v);
        sample_free(&prev);
        prev = cur;
    }

    sample_free(&prev);
    return rc;
}
