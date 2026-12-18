/*
 * hakuX native core, app front end — Android Performance Hint (ADPF).
 *
 * Tensor G5 (sched_pixel) drops mid/prime cores to 533-921 MHz during
 * GPU-paced rendering unless an active ADPF session covers the critical
 * pipeline threads and reports work durations cleanly. Dynamically loaded
 * from libandroid.so so minSdk=28 remains unaffected.
 */
#include "native/app/app.h"
#include "native/core/irq.h"
#include "hw/xbox/hle/prop.h"

#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

typedef struct APerformanceHintManager APerformanceHintManager;
typedef struct APerformanceHintSession APerformanceHintSession;

typedef APerformanceHintManager *(*pfn_get_mgr)(void);
typedef APerformanceHintSession *(*pfn_create_session)(
    APerformanceHintManager *mgr, const int32_t *tids, size_t size, int64_t initial_target_ns);
typedef int (*pfn_report_actual)(APerformanceHintSession *s, int64_t actual_ns);
typedef int (*pfn_set_threads)(APerformanceHintSession *s, const int32_t *tids, size_t size);
typedef void (*pfn_close_session)(APerformanceHintSession *s);
typedef int (*pfn_max_gfx_threads)(void);
typedef int (*pfn_notify_workload_inc)(
    APerformanceHintSession *s, bool cpu, bool gpu, const char *debug_name);

#define ADPF_TARGET_NS 16666667ll
#define ADPF_MAX_TIDS  5u
#define ADPF_RETRY_NS  2000000000ull

static struct {
    bool probed;
    bool enabled;
    void *lib;
    pfn_get_mgr get_mgr;
    pfn_create_session create_session;
    pfn_report_actual report_actual;
    pfn_set_threads set_threads;
    pfn_close_session close_session;
    pfn_max_gfx_threads max_gfx_threads;
    pfn_notify_workload_inc notify_workload_inc;
    APerformanceHintManager *mgr;
    APerformanceHintSession *session;
    size_t cap_tids;
    int32_t tids[ADPF_MAX_TIDS];
    size_t ntids;
    uint64_t last_frame_ns;
    uint64_t last_boost_ns;
    uint64_t last_seen_presented;
    uint64_t retry_ns;          /* no session: the next try */
    int64_t avg_ns;             /* the frame interval, smoothed */
    unsigned poll_n;
} g_adpf = { .enabled = true, .cap_tids = ADPF_MAX_TIDS };

static pid_t cur_tid(void)
{
    return (pid_t)syscall(SYS_gettid);
}

static size_t collect_tids(int32_t present_tid, int32_t out[ADPF_MAX_TIDS])
{
    /* Priority order fits Tensor G5's 5-thread graphics-pipeline cap:
     * 0: hle.render (Vulkan recording/submit)
     * 1: present (window/swapchain)
     * 2: hle-pb (push-buffer decoder)
     * 3: hakux.core (Xbox vCPU/kernel)
     * 4: hle.timeline (timeline watcher) */
    int32_t found[5] = { 0, present_tid, 0, 0, 0 };
    DIR *d = opendir("/proc/self/task");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] < '0' || de->d_name[0] > '9') {
                continue;
            }
            char path[64], comm[32] = "";
            snprintf(path, sizeof(path), "/proc/self/task/%s/comm", de->d_name);
            FILE *f = fopen(path, "r");
            if (!f) {
                continue;
            }
            if (fgets(comm, sizeof(comm), f)) {
                size_t len = strlen(comm);
                if (len && comm[len - 1] == '\n') {
                    comm[len - 1] = '\0';
                }
                int32_t tid = (int32_t)atoi(de->d_name);
                if (tid > 0) {
                    if (!strcmp(comm, "hle.render")) {
                        found[0] = tid;
                    } else if (!strcmp(comm, "hle-pb")) {
                        found[2] = tid;
                    } else if (!strcmp(comm, "hakux.core")) {
                        found[3] = tid;
                    } else if (!strcmp(comm, "hle.timeline")) {
                        found[4] = tid;
                    }
                }
            }
            fclose(f);
        }
        closedir(d);
    }

    size_t cap = g_adpf.cap_tids;
    if (cap == 0 || cap > ADPF_MAX_TIDS) {
        cap = ADPF_MAX_TIDS;
    }
    size_t n = 0;
    for (unsigned i = 0; i < 5 && n < cap; i++) {
        if (found[i] <= 0) {
            continue;
        }
        bool dup = false;
        for (size_t j = 0; j < n; j++) {
            if (out[j] == found[i]) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            out[n++] = found[i];
        }
    }
    return n;
}

static bool adpf_ensure(int32_t present_tid, uint64_t now_ns)
{
    if (!g_adpf.probed) {
        g_adpf.probed = true;
        char v[PROP_VALUE_MAX] = "";
        hle_prop_get("debug.hakux.adpf", v);
        if (!strcmp(v, "0")) {
            g_adpf.enabled = false;
            return false;
        }
        g_adpf.lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!g_adpf.lib) {
            return false;
        }
        g_adpf.get_mgr = (pfn_get_mgr)dlsym(g_adpf.lib, "APerformanceHint_getManager");
        g_adpf.create_session = (pfn_create_session)dlsym(g_adpf.lib, "APerformanceHint_createSession");
        g_adpf.report_actual = (pfn_report_actual)dlsym(g_adpf.lib, "APerformanceHint_reportActualWorkDuration");
        g_adpf.set_threads = (pfn_set_threads)dlsym(g_adpf.lib, "APerformanceHint_setThreads");
        g_adpf.close_session = (pfn_close_session)dlsym(g_adpf.lib, "APerformanceHint_closeSession");
        g_adpf.max_gfx_threads = (pfn_max_gfx_threads)dlsym(
            g_adpf.lib, "APerformanceHint_getMaxGraphicsPipelineThreadsCount");
        g_adpf.notify_workload_inc = (pfn_notify_workload_inc)dlsym(
            g_adpf.lib, "APerformanceHint_notifyWorkloadIncrease");
        if (!g_adpf.get_mgr || !g_adpf.create_session || !g_adpf.report_actual) {
            return false;
        }
        g_adpf.mgr = g_adpf.get_mgr();
        if (!g_adpf.mgr) {
            return false;
        }
        if (g_adpf.max_gfx_threads) {
            int m = g_adpf.max_gfx_threads();
            if (m > 0 && (size_t)m < g_adpf.cap_tids) {
                g_adpf.cap_tids = (size_t)m;
            }
        }
    }
    if (!g_adpf.enabled || !g_adpf.mgr) {
        return false;
    }

    if (!g_adpf.session) {
        /* a device that refuses sessions isn't asked (and /proc/self/task
         * isn't read) at every refresh */
        if (now_ns < g_adpf.retry_ns) {
            return false;
        }
        g_adpf.retry_ns = now_ns + ADPF_RETRY_NS;
    }
    if (!g_adpf.session || (g_adpf.poll_n++ % 120) == 0) {
        char v[PROP_VALUE_MAX] = "";
        hle_prop_get("debug.hakux.adpf", v);
        if (!strcmp(v, "0")) {
            g_adpf.enabled = false;
            if (g_adpf.session && g_adpf.close_session) {
                g_adpf.close_session(g_adpf.session);
                g_adpf.session = NULL;
            }
            return false;
        }
        int32_t tids[ADPF_MAX_TIDS] = { 0 };
        size_t n = collect_tids(present_tid, tids);
        if (!n) {
            return false;
        }
        if (!g_adpf.session) {
            g_adpf.session = g_adpf.create_session(g_adpf.mgr, tids, n, ADPF_TARGET_NS);
            if (g_adpf.session) {
                memcpy(g_adpf.tids, tids, n * sizeof(tids[0]));
                g_adpf.ntids = n;
                nc_log("hakuX-app", "adpf: session active (%zu threads, cap %zu)", n, g_adpf.cap_tids);
            }
        } else if (g_adpf.set_threads &&
                   (n != g_adpf.ntids || memcmp(tids, g_adpf.tids, n * sizeof(tids[0])) != 0)) {
            if (g_adpf.set_threads(g_adpf.session, tids, n) == 0) {
                memcpy(g_adpf.tids, tids, n * sizeof(tids[0]));
                g_adpf.ntids = n;
            }
        }
    }
    return g_adpf.session != NULL;
}

void nc_adpf_frame(uint64_t now_ns, uint64_t presented)
{
    if (nc_paused()) {
        g_adpf.last_frame_ns = 0;
        g_adpf.avg_ns = 0;
        return;
    }
    if (!adpf_ensure((int32_t)cur_tid(), now_ns)) {
        return;
    }
    if (presented <= g_adpf.last_seen_presented) {
        return;
    }
    g_adpf.last_seen_presented = presented;
    const uint64_t prev = g_adpf.last_frame_ns;
    g_adpf.last_frame_ns = now_ns;
    if (!prev || now_ns <= prev) {
        return;
    }
    int64_t dt = (int64_t)(now_ns - prev);
    if (dt < 1000000ll) {
        dt = 1000000ll;
    } else if (dt > 100000000ll) {
        dt = 100000000ll;
    }
    g_adpf.report_actual(g_adpf.session, dt);
    /* an increase is a frame well over the recent ones and the target: a steady
     * 60 or 30 fps isn't one (the durations reported already say it is slow) */
    const int64_t avg = g_adpf.avg_ns ? g_adpf.avg_ns : dt;
    g_adpf.avg_ns = avg + (dt - avg) / 16;
    if (g_adpf.notify_workload_inc && dt > ADPF_TARGET_NS && dt > avg + avg / 4 &&
        now_ns - g_adpf.last_boost_ns >= 500000000ull) {
        g_adpf.last_boost_ns = now_ns;
        g_adpf.notify_workload_inc(g_adpf.session, true, true, "frame");
    }
}
