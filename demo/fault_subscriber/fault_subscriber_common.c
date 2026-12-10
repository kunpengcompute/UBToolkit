#include "fault_subscriber_common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static int g_event_fd = -1;
static volatile sig_atomic_t g_stop = 0;

static const char *event_name(unsigned short id)
{
    switch (id) {
    case ALARM_REBOOT_EVENT:
        return "power_off";
    case ALARM_OOM_EVENT:
        return "oom";
    case ALARM_PANIC_EVENT:
        return "panic";
    case ALARM_KERNEL_REBOOT_EVENT:
        return "kernel_reboot";
    case ALARM_LINK_EVENT:
        return "link";
    default:
        return "unknown";
    }
}

static int write_all(int fd, const char *buf, size_t len)
{
    size_t off = 0;

    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

int event_log_init(void)
{
    const char *path = getenv(EVENT_LOG_ENV);

    if (path == NULL || path[0] == '\0') {
        path = EVENT_LOG_PATH;
    }

    if (mkdir("/var/log/sysSentry", 0750) != 0 && errno != EEXIST) {
        fprintf(stderr, "mkdir /var/log/sysSentry failed: %s\n", strerror(errno));
    }

    g_event_fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    if (g_event_fd < 0) {
        fprintf(stderr, "open event log %s failed: %s\n", path, strerror(errno));
        return -1;
    }

    return 0;
}

void event_log_write(const char *line)
{
    if (g_event_fd < 0) {
        return;
    }

    if (write_all(g_event_fd, line, strlen(line)) != 0) {
        fprintf(stderr, "write event log failed: %s\n", strerror(errno));
        return;
    }

    if (fsync(g_event_fd) != 0) {
        fprintf(stderr, "fsync event log failed: %s\n", strerror(errno));
    }
}

void event_log_close(void)
{
    if (g_event_fd >= 0) {
        fsync(g_event_fd);
        close(g_event_fd);
        g_event_fd = -1;
    }
}

static void handle_stop_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

void install_signal_handlers(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_stop_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
}

int fault_stop_requested(void)
{
    return g_stop;
}

void print_event(const struct fault_event *ev)
{
    char buf[64];
    char line[ALARM_INFO_MAX_PARAS_LEN + 256];
    struct tm tm;
    time_t sec = ev->time.tv_sec;

    localtime_r(&sec, &tm);
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    snprintf(line, sizeof(line), "[%s.%03ld] id=%u type=%s msg=%s\n",
             buf, (long)(ev->time.tv_usec / 1000),
             ev->id, event_name(ev->id), ev->paras);

    fputs(line, stdout);
    fflush(stdout);
    event_log_write(line);
}

static int parse_msgid(const char **sp, unsigned long long *msgid)
{
    const char *s = *sp;
    unsigned long long value = 0;

    if (s == NULL || *s < '0' || *s > '9') {
        return -1;
    }

    do {
        unsigned int digit = (unsigned int)(*s - '0');

        if (value > (ULLONG_MAX - digit) / 10ULL) {
            return -1;
        }
        value = value * 10ULL + digit;
        s++;
    } while (*s >= '0' && *s <= '9');

    *sp = s;
    *msgid = value;
    return 0;
}

static int get_msgid(const char *s, unsigned long long *msgid)
{
    const char *p = s;
    unsigned long long value = 0;

    if (parse_msgid(&p, &value) != 0 || *p != '\0') {
        return -1;
    }
    *msgid = value;
    return 0;
}

static int get_remote(const char *s, unsigned long long *msgid,
                      unsigned int *cna, char *eid)
{
    return (sscanf(s, "%llu_{cna:%u,eid:%39[^}]}",
                   msgid, cna, eid) == 3) ? 0 : -1;
}

static void send_ack(unsigned short id, const char *payload)
{
    int ret = xalarm_report_event(id, (char *)payload, strlen(payload));

    printf("ack id=%u payload=%s ret=%d\n", id, payload, ret);
    fflush(stdout);
}

void make_subscription_filter(struct alarm_subscription_info *filter)
{
    memset(filter, 0, sizeof(*filter));
    filter->id_list[0] = ALARM_REBOOT_EVENT;
    filter->id_list[1] = ALARM_OOM_EVENT;
    filter->id_list[2] = ALARM_PANIC_EVENT;
    filter->id_list[3] = ALARM_KERNEL_REBOOT_EVENT;
    filter->id_list[4] = ALARM_LINK_EVENT;
    filter->len = SUBSCRIBE_NUM;
}

void handle_event(const struct fault_event *ev)
{
    unsigned long long msgid = 0;
    unsigned int cna = 0;
    char eid[64] = {0};
    char ack[256] = {0};

    print_event(ev);

    switch (ev->id) {
    case ALARM_REBOOT_EVENT:
        if (get_msgid(ev->paras, &msgid) != 0) {
            break;
        }
        snprintf(ack, sizeof(ack), "%llu_%lu", msgid, 0UL);
        send_ack(ALARM_REBOOT_ACK_EVENT, ack);
        break;
    case ALARM_OOM_EVENT: {
        const char *paras = ev->paras;

        if (parse_msgid(&paras, &msgid) != 0) {
            break;
        }
        const char *sync_str = strstr(paras, "sync:");
        int sync = (sync_str != NULL) ? atoi(sync_str + 5) : 1;
        if (sync == 1) {
            snprintf(ack, sizeof(ack), "%llu_%lu", msgid, 0UL);
            send_ack(ALARM_OOM_ACK_EVENT, ack);
        } else {
            printf("oom sync=0, no ack needed\n");
        }
        break;
    }
    case ALARM_PANIC_EVENT:
        if (get_remote(ev->paras, &msgid, &cna, eid) != 0) {
            break;
        }
        printf("  source cna=%u eid=%s\n", cna, eid);
        snprintf(ack, sizeof(ack), "%llu_{cna:%u,eid:%s}_%lu",
                 msgid, cna, eid, 0UL);
        send_ack(ALARM_PANIC_ACK_EVENT, ack);
        break;
    case ALARM_KERNEL_REBOOT_EVENT:
        if (get_remote(ev->paras, &msgid, &cna, eid) != 0) {
            break;
        }
        printf("  source cna=%u eid=%s\n", cna, eid);
        snprintf(ack, sizeof(ack), "%llu_{cna:%u,eid:%s}_%lu",
                 msgid, cna, eid, 0UL);
        send_ack(ALARM_KERNEL_REBOOT_ACK_EVENT, ack);
        break;
    case ALARM_LINK_EVENT:
        break;
    default:
        break;
    }
    fflush(stdout);
}
