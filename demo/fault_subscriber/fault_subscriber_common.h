#ifndef FAULT_SUBSCRIBER_COMMON_H
#define FAULT_SUBSCRIBER_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
#include <xalarm/register_xalarm.h>

#define SUBSCRIBE_NUM 5
#define RETRY_TIMES 3
#define RETRY_INTERVAL 1

#define EVENT_LOG_PATH "/var/log/sysSentry/fault_subscriber_events.log"
#define EVENT_LOG_ENV "FAULT_SUBSCRIBER_EVENT_LOG"

struct fault_event {
    unsigned short id;
    struct timeval time;
    const char *paras;
};

int event_log_init(void);
void event_log_write(const char *line);
void event_log_close(void);

void install_signal_handlers(void);
int fault_stop_requested(void);

void make_subscription_filter(struct alarm_subscription_info *filter);
void print_event(const struct fault_event *ev);
void handle_event(const struct fault_event *ev);

#endif
