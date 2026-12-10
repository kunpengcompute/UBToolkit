#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <ubse/ubs_engine_mem.h>
#include <ubse/ubs_error.h>
#include <xalarm/register_xalarm.h>

#define DEF_NAME            "migrate_demo_shm"
#define DEF_SIZE            (64ULL << 20)
#define DEF_ATTACH_WAIT_S   30
#define DEF_POLL_MS         50
#define DEF_MIGRATE_TIMEOUT 120
#define DEF_RETRY_WAIT_S   30
#define DEF_CANCEL_TIMEOUT_S 60
#define DEF_STALL_US        20000

#define PAGE_BYTES 4096UL
#define PAGE_WORDS (PAGE_BYTES / sizeof(uint64_t))
#define META_WORDS 4u
#define PAGE_MAGIC 0x4d4947525f504147ULL

#define OBMM_DEV_FMT "/dev/obmm_shmdev%" PRIu64

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_alarm;

static void on_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void on_alarm(int sig)
{
    (void)sig;
    g_alarm = 1;
}

static void on_fatal(int sig)
{
    static const char msg[] = "FATAL: SIGBUS —— 共享内存后端不可用（迁移失败/STRANDED？）\n";
    ssize_t n = write(STDERR_FILENO, msg, sizeof(msg) - 1);
    (void)n;
    _exit(128 + sig);
}

static void vlog(const char *lvl, const char *fmt, va_list ap)
{
    struct timespec ts;
    struct tm tm;
    char tbuf[32];
    char msg[4096];
    size_t i;

    (void)vsnprintf(msg, sizeof(msg), fmt, ap);
    for (i = 0; msg[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)msg[i];

        if ((ch < 0x20 && ch != '\t') || ch == 0x7f) {
            msg[i] = '?';
        }
    }
    (void)clock_gettime(CLOCK_REALTIME, &ts);
    (void)localtime_r(&ts.tv_sec, &tm);
    (void)strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm);
    (void)fprintf(stdout, "[%s.%03ld] %s %s\n", tbuf, ts.tv_nsec / 1000000L, lvl, msg);
    (void)fflush(stdout);
}

static void logi(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog("INFO ", fmt, ap);
    va_end(ap);
}

static void logw(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog("WARN ", fmt, ap);
    va_end(ap);
}

static void loge(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog("ERROR", fmt, ap);
    va_end(ap);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static uint64_t now_us(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static const char *human_size(uint64_t v, char *buf, size_t n)
{
    if (v >= (1ULL << 30)) {
        (void)snprintf(buf, n, "%.2f GiB", (double)v / (double)(1ULL << 30));
    } else if (v >= (1ULL << 20)) {
        (void)snprintf(buf, n, "%.2f MiB", (double)v / (double)(1ULL << 20));
    } else if (v >= 1024ULL) {
        (void)snprintf(buf, n, "%.2f KiB", (double)v / 1024.0);
    } else {
        (void)snprintf(buf, n, "%" PRIu64 " B", v);
    }
    return buf;
}

static uint64_t round_up(uint64_t v, uint64_t a)
{
    return (v + a - 1) / a * a;
}

static int parse_size(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v;

    errno = 0;
    v = strtoull(s, &end, 0);
    if (errno != 0 || end == s) {
        return -1;
    }
    while (end != NULL && (*end == ' ' || *end == '\t')) {
        end++;
    }
    if (end != NULL && (*end == 'k' || *end == 'K')) {
        v <<= 10;
        end++;
    } else if (end != NULL && (*end == 'm' || *end == 'M')) {
        v <<= 20;
        end++;
    } else if (end != NULL && (*end == 'g' || *end == 'G')) {
        v <<= 30;
        end++;
    }
    if (end != NULL && *end != '\0') {
        return -1;
    }
    if ((uint64_t)v < UBS_MEM_MIN_SIZE) {
        loge("size 必须 >= 4MiB（UBS_MEM_MIN_SIZE）");
        return -1;
    }
    *out = (uint64_t)v;
    return 0;
}

static int parse_uint32(const char *s, uint32_t *out)
{
    char *end = NULL;
    unsigned long v;
    const char *p = s;

    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '-') {
        return -1;
    }
    errno = 0;
    v = strtoul(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v > UINT32_MAX) {
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

static int parse_int(const char *s, int *out)
{
    uint32_t v;

    if (parse_uint32(s, &v) != 0 || v > (uint32_t)INT_MAX) {
        return -1;
    }
    *out = (int)v;
    return 0;
}

static int parse_uint64(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v;
    const char *p = s;

    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '-') {
        return -1;
    }
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') {
        return -1;
    }
    *out = (uint64_t)v;
    return 0;
}

static int parse_slots(const char *s, ubs_mem_nodes_t *nodes)
{
    char *dup = NULL;
    char *tok = NULL;

    (void)memset(nodes, 0, sizeof(*nodes));
    dup = strdup(s);
    if (dup == NULL) {
        return -1;
    }
    tok = strtok(dup, ",; ");
    while (tok != NULL && nodes->node_cnt < UBS_MEM_MAX_SLOT_NUM) {
        uint32_t v;

        if (parse_uint32(tok, &v) != 0) {
            free(dup);
            return -1;
        }
        nodes->slot_ids[nodes->node_cnt++] = v;
        tok = strtok(NULL, ",; ");
    }
    free(dup);
    return nodes->node_cnt > 0 ? 0 : -1;
}

static const char *stage_name(ubs_mem_stage s)
{
    switch (s) {
        case UBSE_NOT_EXIST:         return "NOT_EXIST";
        case UBSE_CREATING:          return "CREATING";
        case UBSE_DELETING:          return "DELETING";
        case UBSE_EXIST:             return "EXIST";
        case UBSE_ERR_ONLY_IMPORT:   return "ERR_ONLY_IMPORT";
        case UBSE_ERR_WAIT_UNEXPORT: return "ERR_WAIT_UNEXPORT";
        case UBSE_ERR_ABNORMAL:      return "ERR_ABNORMAL";
        case UBSE_MIGRATING:         return "MIGRATING";
        default:                     return "UNKNOWN";
    }
}

static const char *state_name(int s)
{
    switch (s) {
        case UBS_MEM_MIGRATE_STATE_INIT:         return "INIT";
        case UBS_MEM_MIGRATE_STATE_EXPORTING:    return "EXPORTING";
        case UBS_MEM_MIGRATE_STATE_DATA_COPYING: return "DATA_COPYING";
        case UBS_MEM_MIGRATE_STATE_FINISHING:    return "FINISHING";
        case UBS_MEM_MIGRATE_STATE_SUCCESS:      return "SUCCESS";
        case UBS_MEM_MIGRATE_STATE_FAILED:       return "FAILED";
        case UBS_MEM_MIGRATE_STATE_CANCELED:     return "CANCELED";
        default:                                 return "UNKNOWN";
    }
}

static int state_from_name(const char *s)
{
    if (s == NULL) {
        return -1;
    }
    if (strcasecmp(s, "INIT") == 0)         return UBS_MEM_MIGRATE_STATE_INIT;
    if (strcasecmp(s, "EXPORTING") == 0)    return UBS_MEM_MIGRATE_STATE_EXPORTING;
    if (strcasecmp(s, "DATA_COPYING") == 0) return UBS_MEM_MIGRATE_STATE_DATA_COPYING;
    if (strcasecmp(s, "FINISHING") == 0)    return UBS_MEM_MIGRATE_STATE_FINISHING;
    if (strcasecmp(s, "SUCCESS") == 0)      return UBS_MEM_MIGRATE_STATE_SUCCESS;
    if (strcasecmp(s, "FAILED") == 0)       return UBS_MEM_MIGRATE_STATE_FAILED;
    if (strcasecmp(s, "CANCELED") == 0)     return UBS_MEM_MIGRATE_STATE_CANCELED;
    return -1;
}

static inline uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

static inline uint64_t pat(uint32_t blk, uint32_t pg, uint64_t seq, uint32_t idx)
{
    uint64_t seed = ((uint64_t)blk << 32) ^ ((uint64_t)pg << 8) ^ seq;
    return mix64(seed ^ (0x9e3779b97f4a7c15ULL * (uint64_t)idx));
}

static uint64_t page_sum(const volatile uint64_t *w)
{
    uint64_t s = 0x9e3779b97f4a7c15ULL;
    for (uint32_t i = 0; i < PAGE_WORDS; i++) {
        if (i == 3) {
            continue;
        }
        s = mix64(s ^ w[i]);
    }
    return s;
}

static void fill_page(volatile uint64_t *w, uint32_t blk, uint32_t pg, uint64_t seq)
{
    w[0] = PAGE_MAGIC;
    w[1] = ((uint64_t)blk << 32) | (uint64_t)pg;
    w[2] = seq;
    w[3] = 0;
    for (uint32_t i = META_WORDS; i < PAGE_WORDS; i++) {
        w[i] = pat(blk, pg, seq, i);
    }
    __sync_synchronize();
    w[3] = page_sum(w);
}

static int page_check(const volatile uint64_t *w, uint32_t *out_blk, uint32_t *out_pg, uint64_t *out_seq)
{
    uint64_t key;
    uint32_t blk;
    uint32_t pg;
    uint64_t seq;

    if (w[0] != PAGE_MAGIC) {
        return -1;
    }
    key = w[1];
    blk = (uint32_t)(key >> 32);
    pg = (uint32_t)(key & 0xffffffffULL);
    seq = w[2];
    if (w[3] != page_sum(w)) {
        return -2;
    }
    for (uint32_t i = META_WORDS; i < PAGE_WORDS; i++) {
        if (w[i] != pat(blk, pg, seq, i)) {
            return -3;
        }
    }
    if (out_blk != NULL) {
        *out_blk = blk;
    }
    if (out_pg != NULL) {
        *out_pg = pg;
    }
    if (out_seq != NULL) {
        *out_seq = seq;
    }
    return 0;
}

static void print_desc(const ubs_mem_shm_desc_t *d, bool show_memids)
{
    char sz[32];

    logi("shm: name=%.*s size=%s unit_size=%zu export_slot=%u host=%.*s stage=%s",
         (int)sizeof(d->name), d->name,
         human_size(d->mem_size, sz, sizeof(sz)), d->unit_size,
         d->export_node.slot_id, HOST_NAME_MAX, d->export_node.host_name,
         stage_name(d->mem_stage));
    logi("import_desc_cnt=%u（本节点视角）", d->import_desc_cnt);
    if (d->import_desc == NULL) {
        return;
    }
    for (uint32_t i = 0; i < d->import_desc_cnt; i++) {
        const ubs_mem_shm_import_desc_t *im = &d->import_desc[i];
        logi("  import[%u]: node_slot=%u memid_cnt=%u stage=%s",
             i, im->import_node.slot_id, im->memid_cnt, stage_name(im->mem_stage));
        if (!show_memids || im->memid_cnt == 0) {
            continue;
        }
        uint32_t lim = im->memid_cnt > 64 ? 64 : im->memid_cnt;
        for (uint32_t k = 0; k < lim; k += 8) {
            char line[256];
            size_t off = 0;
            line[0] = '\0';
            for (uint32_t j = k; j < k + 8 && j < lim; j++) {
                int n = snprintf(line + off, sizeof(line) - off, "%" PRIu64 " ", im->memids[j]);
                if (n < 0 || (size_t)n >= sizeof(line) - off) {
                    break;
                }
                off += (size_t)n;
            }
            logi("    memids[%u..%u]: %s", k, (k + 7 < lim) ? (k + 7) : (lim - 1), line);
        }
        if (im->memid_cnt > lim) {
            logi("    ... 共 %u 块，迁移粒度 = 1 memid（每块 unit_size=%zu 字节）",
                 im->memid_cnt, d->unit_size);
        }
    }
}

static uint32_t probe_export_slot(const char *name, bool *ok)
{
    ubs_mem_shm_desc_t *d = NULL;
    uint32_t slot = 0;

    if (ok != NULL) {
        *ok = false;
    }
    if (ubs_mem_shm_get(name, &d) == 0 && d != NULL) {
        slot = d->export_node.slot_id;
        if (ok != NULL) {
            *ok = true;
        }
    }
    if (d != NULL) {
        free(d);
    }
    return slot;
}

static int run_migration(const char *name, uint32_t dst, int cancel_at, int poll_ms, int timeout_s,
                         int retry_wait_s)
{
    int32_t ret;
    uint64_t t0 = 0;
    uint64_t total_bytes = 0;
    int last_state = -1;
    uint32_t last_migrated = UINT32_MAX;
    bool cancel_sent = false;
    char sz[32];
    uint64_t wait_start = now_ms();

    if (timeout_s <= 0) {
        logw("timeout_s <= 0，使用默认值 %ds", DEF_MIGRATE_TIMEOUT);
        timeout_s = DEF_MIGRATE_TIMEOUT;
    }
    if (poll_ms <= 0) {
        logw("poll_ms <= 0，使用默认值 %dms", DEF_POLL_MS);
        poll_ms = DEF_POLL_MS;
    }
    if (retry_wait_s < 0) {
        logw("retry_wait_s < 0，使用默认值 %ds", DEF_RETRY_WAIT_S);
        retry_wait_s = DEF_RETRY_WAIT_S;
    }

    for (;;) {
        if (g_stop) {
            logw("收到停止信号，停止受理重试");
            return 1;
        }
        ret = ubs_mem_shm_migrate(name, dst);
        if (ret == 0 || ret == UBS_ENGINE_ERR_MIGRATE_IN_PROGRESS || retry_wait_s <= 0) {
            break;
        }
        uint64_t waited = now_ms() - wait_start;
        if (waited >= (uint64_t)retry_wait_s * 1000U) {
            break;
        }
        logw("migrate 返回 %d，1s 后重试（已等待 %.1fs，上限 %ds）",
             ret, (double)waited / 1000.0, retry_wait_s);
        (void)usleep(1000000U);
    }

    if (ret == 0) {
        t0 = now_ms();
        logi("ubs_mem_shm_migrate(%s, dst_slot=%u) 受理成功，master 异步执行", name, dst);
    } else if (ret == UBS_ENGINE_ERR_MIGRATE_IN_PROGRESS) {
        t0 = now_ms();
        logw("migrate 返回 1042（同 name 已有非终态会话），继续观察该会话");
    } else if (ret == UBS_ENGINE_ERR_MASTER_NOT_READY) {
        loge("migrate 被拒绝 ret=%d（1045：master 未就绪/切换中，重试 %ds 后仍失败）", ret, retry_wait_s);
        return 1;
    } else if (ret == UBS_ENGINE_ERR_NOT_EXIST) {
        loge("migrate 被拒绝 ret=%d（1007：master 账本中找不到源 export，重试 %ds 后仍失败）", ret, retry_wait_s);
        return 1;
    } else if (ret == UBS_ERR_PERMISSION_DENIED) {
        loge("migrate 被拒绝 ret=%d（权限不足：需要 mem.shm.migrate）", ret);
        return 1;
    } else if (ret == UBS_ENGINE_ERR_AUTH_FAILED) {
        loge("migrate 被拒绝 ret=%d（资源属主校验未通过）", ret);
        return 1;
    } else if (ret == UBS_ENGINE_ERR_ALLOCATE) {
        loge("migrate 被拒绝 ret=%d（1013：目标节点导出调度失败；用 --provider 创建的内存请改用 --lender）", ret);
        return 1;
    } else if (ret == UBS_ENGINE_ERR_MIGRATE_NOT_ALLOWED) {
        loge("migrate 被拒绝 ret=%d（1043：导出状态、目标节点或导入布局不满足）", ret);
        return 1;
    } else {
        loge("migrate 被拒绝 ret=%d（重试 %ds 后仍失败）", ret, retry_wait_s);
        return 1;
    }

    for (;;) {
        ubs_mem_shm_migrate_desc_t *d = NULL;
        int32_t r;

        if (g_stop) {
            logw("收到停止信号，停止轮询（迁移可能仍在继续）");
            return 1;
        }
        r = ubs_mem_shm_migrate_get(name, &d);

        if (r == 0 && d != NULL) {
            if (d->total_size != 0) {
                total_bytes = d->total_size;
            }
            if ((int)d->state != last_state || d->migrated_memids != last_migrated) {
                logi("state=%s(%d) migrated=%u/%u total=%s src=%u dst=%u elapsed=%.1fs",
                     state_name((int)d->state), (int)d->state,
                     d->migrated_memids, d->total_memids,
                     human_size(d->total_size, sz, sizeof(sz)),
                     d->src_slot_id, d->dst_slot_id,
                     (double)(now_ms() - t0) / 1000.0);
                last_state = (int)d->state;
                last_migrated = d->migrated_memids;
            }
            if (cancel_at >= 0 && !cancel_sent && (int)d->state == cancel_at) {
                int32_t cr = ubs_mem_shm_migrate_cancel(name);
                logi("按 --cancel-at=%s 发起 cancel，ret=%d（0=受理；1043=已过取消点）",
                     state_name(cancel_at), cr);
                cancel_sent = true;
            }
            int st = (int)d->state;
            int32_t ecode = d->error_code;
            char emsg[sizeof(d->error_msg) + 1];
            (void)memcpy(emsg, d->error_msg, sizeof(d->error_msg));
            emsg[sizeof(d->error_msg)] = '\0';
            free(d);

            if (st == UBS_MEM_MIGRATE_STATE_SUCCESS) {
                uint64_t t_success = now_ms();
                ubs_mem_shm_desc_t *sd = NULL;
                int32_t gr = ubs_mem_shm_get(name, &sd);

                if (gr == 0 && sd != NULL) {
                    if (total_bytes == 0 && sd->mem_size != 0) {
                        total_bytes = sd->mem_size;
                    }
                    if (sd->export_node.slot_id == dst) {
                        logi("账本复核：export_slot=%u host=%.*s，与目标一致",
                             sd->export_node.slot_id, HOST_NAME_MAX, sd->export_node.host_name);
                    } else {
                        logw("账本复核：export_slot=%u，期望 %u；以 migrate_get 的 SUCCESS 为准",
                             sd->export_node.slot_id, dst);
                    }
                } else {
                    logw("账本复核失败 ret=%d；以 migrate_get 的 SUCCESS 为准", gr);
                }
                logi("MIGRATE SUCCESS（migrate_get: state=SUCCESS）");
                free(sd);
                {
                    double sec = (double)(t_success - t0) / 1000.0;

                    if (total_bytes > 0 && sec > 0.0) {
                        logi("迁移速度：%.3f GB/s（%llu 字节 / %.3f 秒，从触发迁移到迁移成功）",
                             (double)total_bytes / sec / 1000000000.0,
                             (unsigned long long)total_bytes, sec);
                    } else {
                        logi("迁移速度：无法计算（total_size=%llu，耗时 %.3f 秒）",
                             (unsigned long long)total_bytes, sec);
                    }
                    logi("耗时 %.1fs；业务侧无需重新 mmap，请查看 business 的 BACKEND_MOVED / FULL_VERIFY", sec);
                }
                return 0;
            }
            if (st == UBS_MEM_MIGRATE_STATE_FAILED) {
                loge("MIGRATE FAILED error_code=%d error_msg=%s", ecode, emsg);
                return 2;
            }
            if (st == UBS_MEM_MIGRATE_STATE_CANCELED) {
                logw("MIGRATE CANCELED（已完成块保留，老链路已清理）");
                return 3;
            }
        } else if (r != 0) {
            logw("migrate_get ret=%d（会话尚未可见，继续轮询）", r);
        }

        if ((now_ms() - t0) > (uint64_t)timeout_s * 1000ULL) {
            loge("轮询超时（%ds），可尝试 migrate_demo cancel --name %s", timeout_s, name);
            return 5;
        }
        (void)usleep((useconds_t)poll_ms * 1000U);
    }
}

static void usage_export(void)
{
    (void)printf(
        "用法: migrate_demo export [选项]\n"
        "  -n, --name <名字>       共享内存名，默认 %s\n"
        "  -s, --size <大小>       例如 64M / 256M / 1G，默认 64M\n"
        "  -p, --provider <slot>   候选提供方（例：2）；会写入 providerList，迁移时被继承，与 --lender 互斥\n"
        "  -l, --lender <slot>     指定借出方（create_with_lender，迁移场景推荐；与 --provider 互斥）\n"
        "  -r, --region <slots>    使用范围，例：1,2,3（建议显式包含业务节点与迁移目标）\n"
        "  -c, --cacheable         以 cacheable（CC）模式创建；默认为 NC，平台不支持 NC 时自动改用 CC\n"
        "  -d, --delete-on-exit    Ctrl-C 退出时删除资源（默认保留）\n",
        DEF_NAME);
}

static int cmd_export(int argc, char **argv)
{
    const char *name = DEF_NAME;
    const char *region = NULL;
    uint64_t size = DEF_SIZE;
    uint32_t provider = 0;
    uint32_t lender_slot = 0;
    bool delete_on_exit = false;
    bool cacheable = false;
    bool cacheable_explicit = false;
    uint64_t flag = 0;
    ubs_mem_nodes_t regv;
    ubs_mem_nodes_t provv;
    const ubs_mem_nodes_t *regp = NULL;
    const ubs_mem_nodes_t *provp = NULL;
    uint8_t usr[UBS_MEM_MAX_USR_INFO_LEN];
    int32_t ret;
    ubs_mem_shm_desc_t *desc = NULL;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"size", required_argument, NULL, 's'},
        {"provider", required_argument, NULL, 'p'},
        {"lender", required_argument, NULL, 'l'},
        {"region", required_argument, NULL, 'r'},
        {"cacheable", no_argument, NULL, 'c'},
        {"delete-on-exit", no_argument, NULL, 'd'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:s:p:l:r:cdh", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 's':
                if (parse_size(optarg, &size) != 0) {
                    return 2;
                }
                break;
            case 'p':
                if (parse_uint32(optarg, &provider) != 0) {
                    loge("--provider 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'l':
                if (parse_uint32(optarg, &lender_slot) != 0) {
                    loge("--lender 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'r': region = optarg; break;
            case 'c': cacheable = true; cacheable_explicit = true; break;
            case 'd': delete_on_exit = true; break;
            case 'h': usage_export(); return 0;
            default: usage_export(); return 2;
        }
    }

    if (region != NULL) {
        if (parse_slots(region, &regv) != 0) {
            loge("--region 解析失败: %s", region);
            return 2;
        }
        regp = &regv;
    }
    if (provider != 0) {
        (void)memset(&provv, 0, sizeof(provv));
        provv.node_cnt = 1;
        provv.slot_ids[0] = provider;
        provp = &provv;
    }
    if (lender_slot != 0 && provider != 0) {
        loge("--lender 与 --provider 互斥：迁移场景请用 --lender 指定借出方；"
             "--provider 会写入请求的 providerList，迁移复制旧请求后会把目标节点挡掉");
        return 2;
    }

    (void)memset(usr, 0, sizeof(usr));
    (void)snprintf((char *)usr, sizeof(usr), "migrate_demo");

    {
        char sz[32];
        logi("create: name=%s size=%s %s region=%s",
             name, human_size(size, sz, sizeof(sz)),
             lender_slot != 0 ? "lender=指定（create_with_lender）"
                              : (provp ? "provider=指定" : "provider=自动"),
             regp ? region : "全集群");
    }

    flag = cacheable ? UBS_MEM_FLAG_CACHEABLE : 0;
    {
        ubs_mem_lender_t lender;
        (void)memset(&lender, 0, sizeof(lender));
        lender.lender_size = size;
        lender.slot_id = lender_slot;
        lender.socket_id = UINT32_MAX;
        lender.numa_id = UINT32_MAX;
        lender.port_id = UINT32_MAX;

        ret = (lender_slot != 0) ? ubs_mem_shm_create_with_lender(name, usr, flag, regp, &lender)
                                 : ubs_mem_shm_create(name, size, usr, flag, regp, provp);
        if (ret == UBS_ERR_NOT_SUPPORTED && !cacheable_explicit) {
            logw("create 返回 41（NOT_SUPPORTED）：平台未开启共享内存 NC 模式，改用 cacheable（CC）重试");
            flag = UBS_MEM_FLAG_CACHEABLE;
            ret = (lender_slot != 0) ? ubs_mem_shm_create_with_lender(name, usr, flag, regp, &lender)
                                     : ubs_mem_shm_create(name, size, usr, flag, regp, provp);
            cacheable = (ret == 0);
        }
    }
    if (ret != 0) {
        if (ret == UBS_ERR_NOT_SUPPORTED) {
            loge("create 失败 ret=41（NOT_SUPPORTED）：当前平台不支持所选共享内存模式，可加 --cacheable 重试");
        } else {
            loge("create 失败 ret=%d", ret);
        }
        return 1;
    }

    {
        int32_t gr = -1;
        int tries;

        for (tries = 0; tries < 20; tries++) {
            gr = ubs_mem_shm_get(name, &desc);
            if (gr == 0 && desc != NULL && desc->mem_stage == UBSE_EXIST) {
                break;
            }
            if (desc != NULL) {
                free(desc);
                desc = NULL;
            }
            (void)usleep(300 * 1000U);
        }
        if (gr != 0 || desc == NULL || desc->mem_stage != UBSE_EXIST) {
            loge("create 返回 0，但 ubs_mem_shm_get 复核失败（ret=%d，stage=%s）——不判定导出就绪，请查 master 账本",
                 gr, desc != NULL ? stage_name((int)desc->mem_stage) : "NULL");
            if (desc != NULL) {
                free(desc);
            }
            (void)ubs_mem_shm_delete(name);
            logi("已删除刚创建的 %s，避免留下未就绪资源", name);
            return 1;
        }
        print_desc(desc, true);
        if (lender_slot != 0 && desc->export_node.slot_id != lender_slot) {
            loge("导出节点复核不一致：export_slot=%u，期望 %u——不判定导出就绪",
                 desc->export_node.slot_id, lender_slot);
            free(desc);
            (void)ubs_mem_shm_delete(name);
            logi("已删除刚创建的 %s，避免留下未就绪资源", name);
            return 1;
        }
        logi("导出资源已就绪（ubs_mem_shm_get 复核：stage=EXIST，export_slot=%u），进程保持运行；Ctrl-C 结束%s",
             desc->export_node.slot_id, delete_on_exit ? "并删除资源" : "（资源保留）");
        free(desc);
        desc = NULL;
    }
    while (!g_stop) {
        (void)pause();
    }

    if (delete_on_exit) {
        ret = ubs_mem_shm_delete(name);
        logi("ubs_mem_shm_delete ret=%d", ret);
    } else {
        logi("保留 %s；清理请在迁移后的导出节点执行: migrate_demo cleanup --delete --name %s", name, name);
    }
    return 0;
}

static int cmd_query(int argc, char **argv)
{
    const char *name = DEF_NAME;
    ubs_mem_shm_desc_t *d = NULL;
    int32_t ret;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:h", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 'h':
                (void)printf("用法: migrate_demo query [--name %s]\n", DEF_NAME);
                return 0;
            default:
                return 2;
        }
    }

    ret = ubs_mem_shm_get(name, &d);
    if (ret != 0) {
        loge("ubs_mem_shm_get(%s) 失败 ret=%d", name, ret);
        free(d);
        return 1;
    }
    if (d == NULL) {
        loge("ubs_mem_shm_get(%s) 返回成功但 desc 为空", name);
        return 1;
    }
    print_desc(d, true);
    free(d);
    return 0;
}

struct blk {
    uint64_t memid;
    uint64_t len;
    size_t maplen;
    int fd;
    volatile uint8_t *va;
    uint32_t pages;
};

struct biz_stat {
    uint64_t iters;
    uint64_t checks;
    uint64_t writes;
    uint64_t mismatch;
    uint64_t stalls;
    uint64_t max_stall_us;
};

static void note_latency(struct biz_stat *st, uint64_t dt_us, uint64_t thr_us,
                         uint32_t blk, uint32_t pg, const char *what)
{
    if (dt_us < thr_us) {
        return;
    }
    st->stalls++;
    if (dt_us > st->max_stall_us) {
        st->max_stall_us = dt_us;
    }
    if (st->stalls <= 50) {
        logw("STALL %s block=%u page=%u 用时 %" PRIu64 "us（后端切换/页表重建导致业务短暂挂起）",
             what, blk, pg, dt_us);
    }
}

static void report_bad(struct biz_stat *st, uint32_t blk, uint32_t pg, int rc)
{
    st->mismatch++;
    if (st->mismatch <= 20) {
        logw("DATA_MISMATCH block=%u page=%u rc=%d（-1 magic / -2 校验和 / -3 数据字）",
             blk, pg, rc);
    }
}

static void release_blocks(struct blk *bs, uint32_t n)
{
    if (bs == NULL) {
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (bs[i].va != NULL) {
            (void)munmap((void *)bs[i].va, bs[i].maplen);
            bs[i].va = NULL;
        }
        if (bs[i].fd >= 0) {
            (void)close(bs[i].fd);
            bs[i].fd = -1;
        }
    }
    free(bs);
}

static int open_map_block(const char *path, size_t maplen, bool prefer_nc, void **va_out, bool *used_nc,
                          int *err_nc, int *err_cc)
{
    const int nc_flags = O_RDWR | O_SYNC;
    const int cc_flags = O_RDWR;
    int errs[2] = {0, 0};

    for (int attempt = 0; attempt < 2; attempt++) {
        bool nc = (attempt == 0) ? prefer_nc : !prefer_nc;
        int fd = open(path, nc ? nc_flags : cc_flags);

        if (fd >= 0) {
            void *p = mmap(NULL, maplen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

            if (p != MAP_FAILED) {
                *va_out = p;
                *used_nc = nc;
                return fd;
            }
            errs[nc ? 0 : 1] = errno;
            (void)close(fd);
        } else {
            errs[nc ? 0 : 1] = errno;
        }
    }
    if (err_nc != NULL) {
        *err_nc = errs[0];
    }
    if (err_cc != NULL) {
        *err_cc = errs[1];
    }
    errno = errs[0] != 0 ? errs[0] : errs[1];
    return -1;
}

static void usage_business(void)
{
    (void)printf(
        "用法: migrate_demo business [选项]\n"
        "  -n, --name <名字>        共享内存名，默认 %s\n"
        "  -w, --wait <秒>          等待资源创建的超时，默认 %d\n"
        "  -d, --duration <秒>      运行时长，0=一直运行直到 Ctrl-C\n"
        "      --io                 兼容旧行为：mmap 后持续读写校验；不加时只 attach、不访问共享内存\n"
        "  -i, --interval-ms <毫秒> 仅 --io：每轮之间的 sleep，默认 1\n"
        "  -t, --stall-ms <毫秒>    仅 --io：单次访问超过该值记为卡顿，默认 20\n"
        "  -c, --cacheable          仅 --io：以 CC 模式映射（默认）；open/mmap 失败时自动换 NC 重试\n"
        "      --nc                 仅 --io：以 NC 模式映射；open/mmap 失败时自动换 CC 重试\n",
        DEF_NAME, DEF_ATTACH_WAIT_S);
}

static int cmd_business(int argc, char **argv)
{
    const char *name = DEF_NAME;
    int wait_s = DEF_ATTACH_WAIT_S;
    int duration_s = 0;
    int interval_ms = 1;
    int stall_ms = (int)(DEF_STALL_US / 1000);
    bool cacheable = true;
    bool io_mode = false;
    uint64_t wait_start;
    int open_flags;
    ubs_mem_fd_owner_t owner;
    ubs_mem_shm_desc_t *d = NULL;
    int32_t ret;
    uint64_t deadline;
    uint64_t unit;
    uint64_t mem_size;
    uint32_t memid_cnt = 0;
    uint64_t *memids = NULL;
    uint32_t export_slot = 0;
    struct blk *bs = NULL;
    struct biz_stat st;
    uint64_t seal_start;
    uint64_t seal_pages = 0;
    uint32_t *rot = NULL;
    int rc = 1;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"wait", required_argument, NULL, 'w'},
        {"duration", required_argument, NULL, 'd'},
        {"interval-ms", required_argument, NULL, 'i'},
        {"stall-ms", required_argument, NULL, 't'},
        {"cacheable", no_argument, NULL, 'c'},
        {"nc", no_argument, NULL, 1000},
        {"io", no_argument, NULL, 1001},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:w:d:i:t:ch", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 'w':
                if (parse_int(optarg, &wait_s) != 0) {
                    loge("--wait 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'd':
                if (parse_int(optarg, &duration_s) != 0) {
                    loge("--duration 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'i':
                if (parse_int(optarg, &interval_ms) != 0) {
                    loge("--interval-ms 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 't':
                if (parse_int(optarg, &stall_ms) != 0) {
                    loge("--stall-ms 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'c': cacheable = true; break;
            case 1000: cacheable = false; break;
            case 1001: io_mode = true; break;
            case 'h': usage_business(); return 0;
            default: usage_business(); return 2;
        }
    }
    if (wait_s < 0) {
        wait_s = 0;
    }
    if (interval_ms < 0) {
        interval_ms = 0;
    }
    if (stall_ms <= 0) {
        stall_ms = 20;
    }
    open_flags = cacheable ? O_RDWR : (O_RDWR | O_SYNC);

    owner.uid = getuid();
    owner.gid = getgid();
    owner.pid = getpid();

    deadline = now_ms() + (uint64_t)wait_s * 1000ULL;
    for (;;) {
        ret = ubs_mem_shm_attach(name, &owner, 0, &d);
        if (ret == 0) {
            break;
        }
        if (now_ms() >= deadline) {
            loge("attach(%s) 失败 ret=%d，等待 %ds 超时", name, ret, wait_s);
            return 1;
        }
        logw("attach ret=%d，500ms 后重试（等待 export）", ret);
        (void)usleep(500000U);
    }

    if (d->import_desc == NULL || d->import_desc_cnt == 0 || d->import_desc[0].memid_cnt == 0) {
        loge("attach 成功但 import_desc 为空，无法映射");
        free(d);
        return 1;
    }

    mem_size = d->mem_size;
    memid_cnt = d->import_desc[0].memid_cnt;
    unit = d->unit_size != 0 ? d->unit_size : (mem_size / memid_cnt);
    export_slot = d->export_node.slot_id;

    logi("attach 成功：export_slot=%u import_node=%u memid_cnt=%u unit_size=%zu",
         export_slot, d->import_desc[0].import_node.slot_id, memid_cnt, d->unit_size);
    if (io_mode && d->unit_size != 0 && (d->unit_size % PAGE_BYTES) != 0) {
        logw("unit_size=%zu 不是 4KiB 整数倍，按页截断校验", d->unit_size);
    }

    if (!io_mode) {
        print_desc(d, true);
        logi("attach-only：不 mmap、不读写共享内存，仅保持 import 关系；Ctrl-C 或 --duration 到期退出");
        free(d);
        d = NULL;
        wait_start = now_ms();
        while (!g_stop) {
            if (duration_s > 0 && (now_ms() - wait_start) >= (uint64_t)duration_s * 1000ULL) {
                break;
            }
            (void)usleep(200000U);
        }
        logi("attach-only 结束，进程退出");
        return 0;
    }

    memids = calloc(memid_cnt, sizeof(*memids));
    bs = calloc(memid_cnt, sizeof(*bs));
    rot = calloc(memid_cnt, sizeof(*rot));
    if (bs != NULL) {
        for (uint32_t i = 0; i < memid_cnt; i++) {
            bs[i].fd = -1;
        }
    }
    if (memids == NULL || bs == NULL || rot == NULL) {
        loge("内存不足");
        goto out;
    }
    for (uint32_t i = 0; i < memid_cnt; i++) {
        memids[i] = d->import_desc[0].memids[i];
    }
    free(d);
    d = NULL;

    {
        uint64_t remain = mem_size;
        for (uint32_t i = 0; i < memid_cnt; i++) {
            uint64_t len = unit;
            if (len > remain) {
                len = remain;
            }
            remain -= len;
            bs[i].memid = memids[i];
            bs[i].len = len;
            bs[i].maplen = (size_t)round_up(len, PAGE_BYTES);
            bs[i].pages = (uint32_t)(len / PAGE_BYTES);
        }
    }

    for (uint32_t i = 0; i < memid_cnt; i++) {
        char path[64];
        void *p = NULL;
        bool used_nc = false;
        int err_nc = 0;
        int err_cc = 0;

        if (bs[i].maplen == 0) {
            continue;
        }
        (void)snprintf(path, sizeof(path), OBMM_DEV_FMT, bs[i].memid);
        bs[i].fd = open_map_block(path, bs[i].maplen, (open_flags & O_SYNC) != 0, &p, &used_nc, &err_nc,
                                  &err_cc);
        if (bs[i].fd < 0) {
            const char *s_nc = err_nc != 0 ? strerror(err_nc) : "-";
            const char *s_cc = err_cc != 0 ? strerror(err_cc) : "-";

            loge("%s 打开/映射失败：NC(O_SYNC) errno=%d(%s)，CC(O_RDWR) errno=%d(%s)", path, err_nc, s_nc,
                 err_cc, s_cc);
            goto out;
        }
        bs[i].va = (volatile uint8_t *)p;
        if (i == 0) {
            logi("映射模式：%s", used_nc ? "non-cacheable/NC（O_SYNC）" : "cacheable/CC（NORMAL）");
        }
    }

    logi("已建立 %u 个映射（每块 %zu 字节，块内 %u 页），后续不再 mmap/munmap", memid_cnt,
         bs[0].maplen, bs[0].pages);

    (void)memset(&st, 0, sizeof(st));
    seal_start = now_ms();
    for (uint32_t i = 0; i < memid_cnt; i++) {
        for (uint32_t pg = 0; pg < bs[i].pages; pg++) {
            fill_page((volatile uint64_t *)(bs[i].va + (size_t)pg * PAGE_BYTES), i, pg, 0);
            seal_pages++;
        }
    }
    __sync_synchronize();
    for (uint32_t i = 0; i < memid_cnt; i++) {
        for (uint32_t pg = 0; pg < bs[i].pages; pg++) {
            int r = page_check((const volatile uint64_t *)(bs[i].va + (size_t)pg * PAGE_BYTES),
                               NULL, NULL, NULL);
            if (r != 0) {
                report_bad(&st, i, pg, r);
            }
        }
    }
    {
        uint64_t cost = now_ms() - seal_start;
        char sz[32];
        logi("SEAL 完成：pages=%" PRIu64 " size=%s 用时=%" PRIu64 "ms mismatch=%" PRIu64,
             seal_pages, human_size(seal_pages * PAGE_BYTES, sz, sizeof(sz)), cost, st.mismatch);
    }
    if (st.mismatch != 0) {
        loge("初始数据校验失败，终止");
        goto out;
    }

    logi("业务循环开始：每轮每块 1 页只读校验 + 1 页写后校验；stall 阈值=%dms；duration=%s",
         stall_ms, duration_s > 0 ? "限时" : "直到 Ctrl-C");

    uint64_t loop_start = now_ms();
    uint64_t last_poll = loop_start;
    uint64_t last_report = loop_start;
    uint32_t cur_export = export_slot;
    bool moved = false;

    while (!g_stop) {
        if (duration_s > 0 && (now_ms() - loop_start) >= (uint64_t)duration_s * 1000ULL) {
            break;
        }
        for (uint32_t i = 0; i < memid_cnt; i++) {
            struct blk *b = &bs[i];
            uint32_t pv;
            uint32_t pw;
            uint64_t t;
            uint64_t dt;
            int r;

            if (b->pages == 0 || b->va == NULL) {
                continue;
            }
            pv = rot[i] % b->pages;
            pw = (rot[i] + b->pages / 2 + 1) % b->pages;
            rot[i] = (rot[i] + 1) % b->pages;

            t = now_us();
            r = page_check((const volatile uint64_t *)(b->va + (size_t)pv * PAGE_BYTES),
                           NULL, NULL, NULL);
            dt = now_us() - t;
            st.checks++;
            note_latency(&st, dt, (uint64_t)stall_ms * 1000ULL, i, pv, "read");
            if (r != 0) {
                report_bad(&st, i, pv, r);
            }

            t = now_us();
            fill_page((volatile uint64_t *)(b->va + (size_t)pw * PAGE_BYTES), i, pw, st.iters + 1);
            r = page_check((const volatile uint64_t *)(b->va + (size_t)pw * PAGE_BYTES),
                           NULL, NULL, NULL);
            dt = now_us() - t;
            st.writes++;
            st.checks++;
            note_latency(&st, dt, (uint64_t)stall_ms * 1000ULL, i, pw, "write");
            if (r != 0) {
                report_bad(&st, i, pw, r);
            }
        }
        st.iters++;

        if ((now_ms() - last_poll) >= 2000ULL) {
            bool ok = false;
            uint32_t s = probe_export_slot(name, &ok);
            if (ok && s != cur_export) {
                logi("BACKEND_MOVED export_slot=%u -> %u（原 VA 不变，映射未重建）", cur_export, s);
                cur_export = s;
                moved = true;
            }
            last_poll = now_ms();
        }
        if ((now_ms() - last_report) >= 5000ULL) {
            logi("progress iters=%" PRIu64 " checks=%" PRIu64 " writes=%" PRIu64
                 " mismatch=%" PRIu64 " stalls=%" PRIu64 " max_stall=%" PRIu64 "us export_slot=%u",
                 st.iters, st.checks, st.writes, st.mismatch, st.stalls, st.max_stall_us, cur_export);
            last_report = now_ms();
        }
        if (interval_ms > 0) {
            (void)usleep((useconds_t)interval_ms * 1000U);
        }
    }

    logi("业务循环结束，开始全量校验 %" PRIu64 " 页 ...", seal_pages);
    {
        uint64_t full_bad = 0;
        uint64_t t = now_ms();
        for (uint32_t i = 0; i < memid_cnt; i++) {
            for (uint32_t pg = 0; pg < bs[i].pages; pg++) {
                int r = page_check((const volatile uint64_t *)(bs[i].va + (size_t)pg * PAGE_BYTES),
                                   NULL, NULL, NULL);
                if (r != 0) {
                    full_bad++;
                    report_bad(&st, i, pg, r);
                }
            }
        }
        logi("FULL_VERIFY pages=%" PRIu64 " bad=%" PRIu64 " 用时=%" PRIu64 "ms",
             seal_pages, full_bad, now_ms() - t);
    }

    logi("统计: iters=%" PRIu64 " checks=%" PRIu64 " writes=%" PRIu64
         " mismatch=%" PRIu64 " stalls=%" PRIu64 " max_stall=%" PRIu64 "us",
         st.iters, st.checks, st.writes, st.mismatch, st.stalls, st.max_stall_us);
    logi("导出节点: %u -> %u（%s）；VA 首地址=%p 未变化", export_slot, cur_export,
         moved ? "已观测到迁移" : "未观测到变化（确认迁移是否执行）", (const void *)bs[0].va);
    if (st.mismatch == 0 && st.checks > 0) {
        logi("RESULT: PASS —— 数据一致性校验通过（checks=%" PRIu64 "，mismatch=0）；"
             "导出节点状态来自 ubs_mem_shm_get，本次%s观测到后端切换",
             st.checks, moved ? "已" : "未");
        rc = 0;
    } else {
        loge("RESULT: FAIL —— mismatch=%" PRIu64, st.mismatch);
        rc = 1;
    }

out:
    if (d != NULL) {
        free(d);
    }
    release_blocks(bs, memid_cnt);
    free(memids);
    free(rot);
    return rc;
}

static bool accept_event(const struct alarm_msg *msg, const char *src_eid,
                         bool has_cna, uint32_t src_cna)
{
    char payload[ALARM_INFO_MAX_PARAS_LEN + 1];
    unsigned long long msgid = 0;
    unsigned cna = 0;
    char eid[192];
    int n;

    if (msg->usAlarmId != ALARM_PANIC_EVENT && msg->usAlarmId != ALARM_KERNEL_REBOOT_EVENT) {
        return false;
    }
    (void)memcpy(payload, msg->pucParas, ALARM_INFO_MAX_PARAS_LEN);
    payload[ALARM_INFO_MAX_PARAS_LEN] = '\0';
    logi("EVENT id=%u time=%ld.%06ld payload=%s", (unsigned)msg->usAlarmId,
         (long)msg->AlarmTime.tv_sec, (long)msg->AlarmTime.tv_usec, payload);

    (void)memset(eid, 0, sizeof(eid));
    n = sscanf(payload, "%llu_{cna:%u,eid:%191[^}]}", &msgid, &cna, eid);
    if (n != 3) {
        logw("payload 解析失败（期望 msgid_{cna:N,eid:E}），忽略");
        return false;
    }
    logi("FAULT_EVENT msgid=%llu cna=%u eid=%s", msgid, cna, eid);

    if (has_cna && cna != src_cna) {
        logi("忽略：cna=%u != 期望 %u", cna, src_cna);
        return false;
    }
    if (src_eid != NULL && strstr(eid, src_eid) == NULL) {
        logi("忽略：eid 中不含 %s", src_eid);
        return false;
    }
    return true;
}

static void usage_watch(void)
{
    (void)printf(
        "用法: migrate_demo watch -n <名字> --dst-slot <目标slot> [选项]\n"
        "  -n, --name <名字>          共享内存名，默认 %s\n"
        "      --dst-slot <slot>      迁移目标节点（必填，例：3）\n"
        "      --src-slot <slot>      故障导出节点 slot（仅用于日志，例：2）\n"
        "      --src-cna <cna>        只接受该 cna 的 1007/1009 事件（强烈建议填节点2 的 cna）\n"
        "      --src-eid <eid>        只接受 payload eid 中包含该串的事件\n"
        "      --window <秒>          等待故障事件的时长，默认 900\n"
        "      --poll-ms <毫秒>       迁移进度轮询间隔，默认 %d\n"
        "      --cancel-at <STATE>    观察到该状态时调 cancel（演练用，如 EXPORTING）\n"
        "      --migrate-timeout <秒> 迁移轮询超时，默认 %d\n"
        "      --retry-wait <秒>      受理返回任意错误码时每秒重试，默认 %d；0 关闭\n"
        "                             （--master-wait 为同义别名）\n"
        "      --skip-xalarm          不订阅，立即发起迁移（只验证迁移段）\n",
        DEF_NAME, DEF_POLL_MS, DEF_MIGRATE_TIMEOUT, DEF_RETRY_WAIT_S);
}

static int cmd_watch(int argc, char **argv)
{
    const char *name = DEF_NAME;
    const char *src_eid = NULL;
    uint32_t dst_slot = 0;
    uint32_t src_slot = 0;
    uint32_t src_cna = 0;
    bool has_src_slot = false;
    bool has_cna = false;
    bool skip_xalarm = false;
    int window_s = 900;
    int poll_ms = DEF_POLL_MS;
    int migrate_timeout_s = DEF_MIGRATE_TIMEOUT;
    int retry_wait_s = DEF_RETRY_WAIT_S;
    int cancel_at = -1;
    struct alarm_subscription_info filter;
    struct alarm_register *reg = NULL;
    struct sigaction sa;
    bool matched = false;
    int32_t ret;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"dst-slot", required_argument, NULL, 1000},
        {"src-slot", required_argument, NULL, 1001},
        {"src-cna", required_argument, NULL, 1002},
        {"src-eid", required_argument, NULL, 1003},
        {"window", required_argument, NULL, 1004},
        {"poll-ms", required_argument, NULL, 1005},
        {"cancel-at", required_argument, NULL, 1006},
        {"migrate-timeout", required_argument, NULL, 1007},
        {"skip-xalarm", no_argument, NULL, 1008},
        {"retry-wait", required_argument, NULL, 1009},
        {"master-wait", required_argument, NULL, 1009},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:h", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 1000:
                if (parse_uint32(optarg, &dst_slot) != 0) {
                    loge("--dst-slot 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1001:
                if (parse_uint32(optarg, &src_slot) != 0) {
                    loge("--src-slot 参数无效: %s", optarg);
                    return 2;
                }
                has_src_slot = true;
                break;
            case 1002:
                if (parse_uint32(optarg, &src_cna) != 0) {
                    loge("--src-cna 参数无效: %s", optarg);
                    return 2;
                }
                has_cna = true;
                break;
            case 1003: src_eid = optarg; break;
            case 1004:
                if (parse_int(optarg, &window_s) != 0) {
                    loge("--window 参数无效: %s", optarg);
                    return 2;
                }
                if (window_s < 0) {
                    loge("--window 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1005:
                if (parse_int(optarg, &poll_ms) != 0) {
                    loge("--poll-ms 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1006:
                cancel_at = state_from_name(optarg);
                if (cancel_at < 0 && parse_int(optarg, &cancel_at) != 0) {
                    loge("--cancel-at 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1007:
                if (parse_int(optarg, &migrate_timeout_s) != 0) {
                    loge("--migrate-timeout 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1008: skip_xalarm = true; break;
            case 1009:
                if (parse_int(optarg, &retry_wait_s) != 0) {
                    loge("--retry-wait 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'h': usage_watch(); return 0;
            default: usage_watch(); return 2;
        }
    }

    if (dst_slot == 0) {
        loge("必须指定 --dst-slot（迁移目标节点）");
        usage_watch();
        return 2;
    }
    if (poll_ms <= 0) {
        poll_ms = DEF_POLL_MS;
    }
    if (migrate_timeout_s <= 0) {
        logw("--migrate-timeout <= 0，使用默认值 %ds", DEF_MIGRATE_TIMEOUT);
        migrate_timeout_s = DEF_MIGRATE_TIMEOUT;
    }
    if (retry_wait_s < 0) {
        logw("--retry-wait < 0，使用默认值 %ds", DEF_RETRY_WAIT_S);
        retry_wait_s = DEF_RETRY_WAIT_S;
    }

    if (skip_xalarm) {
        logw("--skip-xalarm：跳过故障订阅，直接发起迁移");
        return run_migration(name, dst_slot, cancel_at, poll_ms, migrate_timeout_s, retry_wait_s);
    }

    (void)memset(&filter, 0, sizeof(filter));
    filter.id_list[0] = ALARM_PANIC_EVENT;
    filter.id_list[1] = ALARM_KERNEL_REBOOT_EVENT;
    filter.len = 2;

    ret = xalarm_register_event(&reg, filter);
    if (ret != 0) {
        loge("xalarm_register_event 失败 ret=%d（检查 xalarmd 是否运行、是否有权限）", ret);
        return 1;
    }
    if (has_src_slot) {
        logi("已订阅 xalarm 事件 1007(Panic)/1009(KernelReboot)，等待故障事件（--src-slot=%u 仅作标记，不校验来源） ...",
             src_slot);
    } else {
        logi("已订阅 xalarm 事件 1007(Panic)/1009(KernelReboot)，等待故障事件 ...");
    }

    (void)memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_alarm;
    (void)sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    (void)sigaction(SIGALRM, &sa, NULL);
    if (window_s > 0) {
        (void)alarm((unsigned)window_s);
    }

    while (!g_stop && !g_alarm) {
        struct alarm_msg msg;
        int r;

        if (reg == NULL) {
            logi("重建 xalarm 订阅 ...");
            if (xalarm_register_event(&reg, filter) != 0) {
                logw("xalarm 重新订阅失败，1s 后重试");
                (void)usleep(1000000U);
                continue;
            }
            logi("xalarm 订阅已重建");
        }

        (void)memset(&msg, 0, sizeof(msg));
        r = xalarm_get_event(&msg, reg);
        if (r != 0) {
            if (g_alarm || g_stop) {
                break;
            }
            logw("xalarm_get_event ret=%d，丢弃旧订阅后重试", r);

            reg = NULL;
            continue;
        }

        if (accept_event(&msg, src_eid, has_cna, src_cna)) {
            matched = true;
            break;
        }
    }

    (void)alarm(0);
    reg = NULL;

    if (!matched) {
        loge("等待故障事件结束（window=%ds），未触发迁移", window_s);
        return 4;
    }

    logi("事件已确认，跳过 xalarm 退订并开始迁移");

    if (has_src_slot) {
        logi("FAULT_CONFIRMED：故障节点标记=%u（未校验），允许把 %s 迁到节点%u", src_slot, name, dst_slot);
    } else if (has_cna) {
        logi("FAULT_CONFIRMED：事件来源 CNA=%u，允许把 %s 迁到节点%u", src_cna, name, dst_slot);
    } else {
        logw("未指定 --src-cna/--src-eid，接受任意来源事件（仅演练时这样用）");
    }
    return run_migration(name, dst_slot, cancel_at, poll_ms, migrate_timeout_s, retry_wait_s);
}

static int cmd_migrate(int argc, char **argv)
{
    const char *name = DEF_NAME;
    uint32_t dst = 0;
    int poll_ms = DEF_POLL_MS;
    int timeout_s = DEF_MIGRATE_TIMEOUT;
    int retry_wait_s = DEF_RETRY_WAIT_S;
    int cancel_at = -1;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"dst-slot", required_argument, NULL, 1000},
        {"poll-ms", required_argument, NULL, 1001},
        {"cancel-at", required_argument, NULL, 1002},
        {"migrate-timeout", required_argument, NULL, 1003},
        {"retry-wait", required_argument, NULL, 1004},
        {"master-wait", required_argument, NULL, 1004},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:h", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 1000:
                if (parse_uint32(optarg, &dst) != 0) {
                    loge("--dst-slot 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1001:
                if (parse_int(optarg, &poll_ms) != 0) {
                    loge("--poll-ms 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1002:
                cancel_at = state_from_name(optarg);
                if (cancel_at < 0 && parse_int(optarg, &cancel_at) != 0) {
                    loge("--cancel-at 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1003:
                if (parse_int(optarg, &timeout_s) != 0) {
                    loge("--migrate-timeout 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1004:
                if (parse_int(optarg, &retry_wait_s) != 0) {
                    loge("--retry-wait 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'h':
                (void)printf("用法: migrate_demo migrate --dst-slot 3 [--name %s] [--cancel-at EXPORTING]\n"
                             "       [--poll-ms 50] [--migrate-timeout 120] [--retry-wait 30]\n",
                             DEF_NAME);
                return 0;
            default:
                return 2;
        }
    }
    if (dst == 0) {
        loge("必须指定 --dst-slot");
        return 2;
    }
    if (poll_ms <= 0) {
        logw("--poll-ms <= 0，使用默认值 %dms", DEF_POLL_MS);
        poll_ms = DEF_POLL_MS;
    }
    if (timeout_s <= 0) {
        logw("--migrate-timeout <= 0，使用默认值 %ds", DEF_MIGRATE_TIMEOUT);
        timeout_s = DEF_MIGRATE_TIMEOUT;
    }
    if (retry_wait_s < 0) {
        logw("--retry-wait < 0，使用默认值 %ds", DEF_RETRY_WAIT_S);
        retry_wait_s = DEF_RETRY_WAIT_S;
    }
    return run_migration(name, dst, cancel_at, poll_ms, timeout_s, retry_wait_s);
}

static int cmd_cancel(int argc, char **argv)
{
    const char *name = DEF_NAME;
    int poll_ms = DEF_POLL_MS;
    int timeout_s = DEF_CANCEL_TIMEOUT_S;
    ubs_mem_shm_migrate_desc_t *d = NULL;
    int32_t ret;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"poll-ms", required_argument, NULL, 1000},
        {"timeout", required_argument, NULL, 1001},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:h", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 1000:
                if (parse_int(optarg, &poll_ms) != 0) {
                    loge("--poll-ms 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 1001:
                if (parse_int(optarg, &timeout_s) != 0) {
                    loge("--timeout 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'h':
                (void)printf("用法: migrate_demo cancel [--name %s]\n", DEF_NAME);
                return 0;
            default:
                return 2;
        }
    }

    if (poll_ms <= 0) {
        poll_ms = DEF_POLL_MS;
    }
    if (timeout_s <= 0) {
        logw("--timeout <= 0，使用默认值 %ds", DEF_CANCEL_TIMEOUT_S);
        timeout_s = DEF_CANCEL_TIMEOUT_S;
    }

    ret = ubs_mem_shm_migrate_cancel(name);
    logi("ubs_mem_shm_migrate_cancel(%s) ret=%d（0=受理；1043=已过取消点）", name, ret);
    if (ret != 0) {
        return 1;
    }

    uint64_t t0 = now_ms();
    while ((now_ms() - t0) < (uint64_t)timeout_s * 1000ULL) {
        if (g_stop) {
            logw("收到停止信号，停止等待 CANCELED");
            return 1;
        }
        ret = ubs_mem_shm_migrate_get(name, &d);
        if (ret == 0 && d != NULL) {
            logi("state=%s(%d)", state_name((int)d->state), (int)d->state);
            if (d->state == UBS_MEM_MIGRATE_STATE_CANCELED) {
                free(d);
                return 0;
            }
            free(d);
            d = NULL;
        }
        (void)usleep((useconds_t)poll_ms * 1000U);
    }
    loge("等待 CANCELED 超时");
    return 1;
}

static int cmd_fake_fault(int argc, char **argv)
{
    int event = ALARM_PANIC_EVENT;
    uint32_t cna = 0;
    const char *eid = "0:0:0:0:0:0:0:6";
    uint64_t msgid = 0;
    char payload[512];
    int n;
    int32_t ret;
    int c;

    static const struct option lo[] = {
        {"event", required_argument, NULL, 'e'},
        {"cna", required_argument, NULL, 'c'},
        {"eid", required_argument, NULL, 'i'},
        {"msgid", required_argument, NULL, 'm'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "e:c:i:m:h", lo, NULL)) != -1) {
        switch (c) {
            case 'e':
                if (parse_int(optarg, &event) != 0) {
                    loge("--event 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'c':
                if (parse_uint32(optarg, &cna) != 0) {
                    loge("--cna 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'i': eid = optarg; break;
            case 'm':
                if (parse_uint64(optarg, &msgid) != 0) {
                    loge("--msgid 参数无效: %s", optarg);
                    return 2;
                }
                break;
            case 'h':
                (void)printf("用法: migrate_demo fake-fault --cna <节点2 cna> [--event 1007|1009] "
                             "[--eid <eid>] [--msgid N]\n");
                return 0;
            default:
                return 2;
        }
    }

    if (msgid == 0) {
        msgid = (uint64_t)time(NULL);
    }
    n = snprintf(payload, sizeof(payload), "%" PRIu64 "_{cna:%u,eid:%s}", msgid, cna, eid);
    if (n <= 0 || (size_t)n >= sizeof(payload)) {
        return 2;
    }
    logi("report event %d payload=%s", event, payload);
    ret = xalarm_report_event((unsigned short)event, payload, (size_t)n);
    if (ret != 0) {
        loge("xalarm_report_event 失败 ret=%d（xalarmd 是否运行？）", ret);
        return 1;
    }
    logi("已上报；节点1 的 watch 若配置了 --src-cna=%u 应能收到并触发迁移", cna);
    return 0;
}

static int cmd_cleanup(int argc, char **argv)
{
    const char *name = DEF_NAME;
    bool do_detach = false;
    bool do_delete = false;
    int32_t ret;
    int c;

    static const struct option lo[] = {
        {"name", required_argument, NULL, 'n'},
        {"detach", no_argument, NULL, 1000},
        {"delete", no_argument, NULL, 1001},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    optind = 1;
    while ((c = getopt_long(argc, argv, "n:h", lo, NULL)) != -1) {
        switch (c) {
            case 'n': name = optarg; break;
            case 1000: do_detach = true; break;
            case 1001: do_delete = true; break;
            case 'h':
                (void)printf("用法: migrate_demo cleanup [--name %s] [--detach] [--delete]\n", DEF_NAME);
                return 0;
            default:
                return 2;
        }
    }
    if (!do_detach && !do_delete) {
        do_detach = true;
    }

    if (do_detach) {
        ret = ubs_mem_shm_detach(name);
        logi("ubs_mem_shm_detach(%s) ret=%d", name, ret);
    }
    if (do_delete) {
        ret = ubs_mem_shm_delete(name);
        logi("ubs_mem_shm_delete(%s) ret=%d（标记删除，attach 全解除后真正释放）", name, ret);
    }
    return 0;
}

static void usage(void)
{
    (void)printf(
        "migrate_demo —— 共享内存故障迁移演示（三节点：2 导出 / 1 业务+订阅 / 3 迁移目标）\n"
        "\n"
        "子命令：\n"
        "  export      节点2：创建并导出一段共享内存\n"
        "  query       任意节点：查询描述与分块 memid（迁移粒度）\n"
        "  business    节点1：attach 并保持导入；默认不 mmap/读写，--io 才做读写校验\n"
        "  watch       节点1：订阅 1007/1009，确认来源后发起迁移并轮询状态\n"
        "  migrate     直接发起迁移（不经过 xalarm，便于先验证迁移段）\n"
        "  cancel      取消迁移（仅 INIT/EXPORTING 可取消）\n"
        "  fake-fault  模拟节点2 的 1007/1009 事件（演练，不真 panic）\n"
        "  cleanup     detach / delete 资源\n");
}

int main(int argc, char **argv)
{
    struct sigaction sa;
    const char *cmd;

    (void)setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc < 2) {
        usage();
        return 2;
    }

    (void)memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop;
    (void)sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);

    (void)memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_fatal;
    (void)sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    (void)sigaction(SIGBUS, &sa, NULL);

    cmd = argv[1];
    if (strcmp(cmd, "export") == 0) {
        return cmd_export(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "query") == 0) {
        return cmd_query(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "business") == 0) {
        return cmd_business(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "watch") == 0) {
        return cmd_watch(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "migrate") == 0) {
        return cmd_migrate(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "cancel") == 0) {
        return cmd_cancel(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "fake-fault") == 0) {
        return cmd_fake_fault(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "cleanup") == 0) {
        return cmd_cleanup(argc - 1, argv + 1);
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        usage();
        return 0;
    }

    loge("未知子命令: %s", cmd);
    usage();
    return 2;
}
