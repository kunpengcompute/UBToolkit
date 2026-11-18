#include "fault_subscriber_common.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define POLL_TIMEOUT_MS 1000

static int register_events(struct alarm_register **reg)
{
    struct alarm_subscription_info filter;
    int ret = -1;

    make_subscription_filter(&filter);
    for (int i = 0; i < RETRY_TIMES && !fault_stop_requested(); i++) {
        ret = xalarm_register_event(reg, filter);
        if (ret == 0) {
            return 0;
        }
        fprintf(stderr, "register failed: %d, retry %d/%d\n",
                ret, i + 1, RETRY_TIMES);
        sleep(RETRY_INTERVAL);
    }
    return ret;
}

int main(void)
{
    char start_line[256];
    struct alarm_register *reg = NULL;
    struct alarm_msg msg;

    setvbuf(stdout, NULL, _IOLBF, 0);

    if (event_log_init() != 0) {
        return 1;
    }

    install_signal_handlers();

    snprintf(start_line, sizeof(start_line),
             "subscriber start (blocking) pid=%d events=1003,1005,1007,1009,1016\n",
             (int)getpid());
    fputs(start_line, stdout);
    fflush(stdout);
    event_log_write(start_line);

    while (!fault_stop_requested()) {
        int ret;

        reg = NULL;
        ret = register_events(&reg);
        if (fault_stop_requested()) {
            break;
        }
        if (ret != 0) {
            sleep(RETRY_INTERVAL);
            continue;
        }

        printf("registered, waiting for events...\n");
        fflush(stdout);

        while (!fault_stop_requested()) {
            struct pollfd pfd;
            struct fault_event ev;
            int poll_ret;

            pfd.fd = reg->register_fd;
            pfd.events = POLLIN;
            pfd.revents = 0;

            poll_ret = poll(&pfd, 1, POLL_TIMEOUT_MS);
            if (poll_ret < 0) {
                if (errno == EINTR) {
                    continue;
                }
                fprintf(stderr, "poll failed: %s, re-register\n", strerror(errno));
                break;
            }
            if (poll_ret == 0) {
                continue;
            }

            memset(&msg, 0, sizeof(msg));
            ret = xalarm_get_event(&msg, reg);
            if (ret == 0) {
                ev.id = msg.usAlarmId;
                ev.time = msg.AlarmTime;
                ev.paras = msg.pucParas;
                handle_event(&ev);
                continue;
            }
            fprintf(stderr, "xalarm_get_event failed: %d, re-register\n", ret);
            if (ret == -ENOTCONN || ret == -EBADF ||
                ret == -ECONNRESET || ret == -EPIPE) {
                reg = NULL;
            }
            break;
        }

        if (fault_stop_requested()) {
            break;
        }
        if (reg != NULL) {
            xalarm_unregister_event(&reg);
        }
        sleep(RETRY_INTERVAL);
    }

    if (reg != NULL) {
        xalarm_unregister_event(&reg);
    }

    event_log_write("subscriber stop\n");
    event_log_close();

    printf("unregistered, exiting\n");
    fflush(stdout);

    return 0;
}
