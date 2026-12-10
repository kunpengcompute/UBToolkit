#include "fault_subscriber_common.h"

#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>

#define WAIT_INTERVAL 1

static void alarm_callback(struct alarm_info *info)
{
    struct fault_event ev;

    if (info == NULL) {
        return;
    }

    ev.id = info->usAlarmId;
    ev.time = info->AlarmTime;
    ev.paras = info->pucParas;
    handle_event(&ev);
}

static int register_events(void)
{
    struct alarm_subscription_info filter;
    int ret = -1;

    make_subscription_filter(&filter);
    for (int i = 0; i < RETRY_TIMES && !fault_stop_requested(); i++) {
        ret = xalarm_Register(alarm_callback, filter);
        if (ret == 0) {
            return 0;
        }
        fprintf(stderr, "xalarm_Register failed: %d, retry %d/%d\n",
                ret, i + 1, RETRY_TIMES);
        sleep(RETRY_INTERVAL);
    }
    return ret;
}

int main(void)
{
    char start_line[256];
    bool registered = false;

    setvbuf(stdout, NULL, _IOLBF, 0);

    if (event_log_init() != 0) {
        return 1;
    }

    install_signal_handlers();

    snprintf(start_line, sizeof(start_line),
             "subscriber start (callback) pid=%d events=1003,1005,1007,1009,1016\n",
             (int)getpid());
    fputs(start_line, stdout);
    fflush(stdout);
    event_log_write(start_line);

    for (;;) {
        if (fault_stop_requested()) {
            break;
        }
        if (register_events() == 0) {
            registered = true;
            break;
        }
        sleep(RETRY_INTERVAL);
    }

    if (registered) {
        printf("registered (callback mode), waiting for events...\n");
        fflush(stdout);
        while (!fault_stop_requested()) {
            sleep(WAIT_INTERVAL);
        }
        xalarm_UnRegister(0);
    }

    event_log_write("subscriber stop\n");
    event_log_close();

    printf("unregistered, exiting\n");
    fflush(stdout);

    return 0;
}
