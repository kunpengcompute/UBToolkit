#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>
#include <signal.h>
#include <getopt.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/prctl.h>

#define ENV_ENABLE "FAULT_INJECTOR_ENABLE"
#define DEFAULT_OOM_MB 2048
#define DEFAULT_HOLD_SEC 60
#define COUNTDOWN_SEC 5

static void usage(const char *prog)
{
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  %s --global --yes [--mb N] [--hold S]\n", prog);
    fprintf(stderr, "\n");
    fprintf(stderr, "Triggers a global OOM in a test VM.\n");
    fprintf(stderr, "Destructive actions require %s=1 and --yes (or typing YES).\n",
            ENV_ENABLE);
}

static int parse_positive_int(const char *s, int *value)
{
    char *end = NULL;
    long v;

    if (s == NULL || *s < '0' || *s > '9') {
        return -1;
    }

    errno = 0;
    v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v <= 0 || v > INT_MAX) {
        return -1;
    }

    *value = (int)v;
    return 0;
}

static int write_file(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }

    size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    int saved = errno;
    close(fd);
    errno = saved;

    return (n == (ssize_t)len) ? 0 : -1;
}

static void require_root(void)
{
    if (geteuid() != 0) {
        fprintf(stderr, "must run as root\n");
        exit(1);
    }
}

static void require_enable(void)
{
    const char *v = getenv(ENV_ENABLE);

    if (v == NULL || strcmp(v, "1") != 0) {
        fprintf(stderr, "refusing destructive action: set %s=1 first\n", ENV_ENABLE);
        exit(1);
    }
}

static void confirm_action(const char *what, bool yes)
{
    if (!yes) {
        char buf[32];

        fprintf(stderr, "About to %s. This is destructive.\nType YES to continue: ", what);
        fflush(stderr);
        if (fgets(buf, sizeof(buf), stdin) == NULL || strcmp(buf, "YES\n") != 0) {
            fprintf(stderr, "aborted\n");
            exit(1);
        }
    }

    for (int i = COUNTDOWN_SEC; i > 0; i--) {
        fprintf(stderr, "%s in %d second(s)...\n", what, i);
        sleep(1);
    }
}

static void memhog(size_t mb)
{
    const size_t chunk = 1024 * 1024;

    for (size_t i = 0; i < mb; i++) {
        char *p = malloc(chunk);
        if (p == NULL) {
            fprintf(stderr, "memhog: malloc failed at %zu MB\n", i);
            _exit(2);
        }
        memset(p, 0x5a, chunk);
        if ((i % 256) == 0) {
            fprintf(stderr, "memhog: allocated %zu MB\n", i);
        }
    }

    fprintf(stderr, "memhog: holding %zu MB, pid=%d\n", mb, getpid());
    for (;;) {
        pause();
    }
}

static int wait_child(pid_t pid, int hold_sec)
{
    int status = 0;

    for (int i = 0; i < hold_sec; i++) {
        pid_t ret = waitpid(pid, &status, WNOHANG);
        if (ret == pid) {
            return status;
        }
        if (ret < 0 && errno != EINTR) {
            return -1;
        }
        sleep(1);
    }

    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return status;
}

static void report_child(int status)
{
    if (status < 0) {
        fprintf(stderr, "failed to wait for memhog\n");
    } else if (WIFSIGNALED(status)) {
        fprintf(stderr, "memhog killed by signal %d\n", WTERMSIG(status));
    } else if (WIFEXITED(status)) {
        fprintf(stderr, "memhog exited with code %d\n", WEXITSTATUS(status));
    }
}

static int oom_global(size_t mb, int hold_sec)
{
    if (write_file("/proc/self/oom_score_adj", "-1000") != 0) {
        fprintf(stderr, "warning: failed to set parent oom_score_adj: %s\n", strerror(errno));
    }

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }

    if (pid == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
            perror("prctl");
            _exit(3);
        }
        if (write_file("/proc/self/oom_score_adj", "1000") != 0) {
            fprintf(stderr, "warning: failed to set child oom_score_adj: %s\n", strerror(errno));
        }
        memhog(mb);
        _exit(0);
    }

    fprintf(stderr, "started global memhog pid=%d, mb=%zu\n", (int)pid, mb);
    int status = wait_child(pid, hold_sec);
    report_child(status);
    return 0;
}

int main(int argc, char **argv)
{
    int mb = DEFAULT_OOM_MB;
    int hold = DEFAULT_HOLD_SEC;
    bool yes = false;

    static struct option long_opts[] = {
        {"mb", required_argument, NULL, 'm'},
        {"global", no_argument, NULL, 'g'},
        {"hold", required_argument, NULL, 'H'},
        {"yes", no_argument, NULL, 'y'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'm':
            if (parse_positive_int(optarg, &mb) != 0) {
                fprintf(stderr, "invalid --mb value: %s\n", optarg);
                return 1;
            }
            break;
        case 'g':
            break;
        case 'H':
            if (parse_positive_int(optarg, &hold) != 0) {
                fprintf(stderr, "invalid --hold value: %s\n", optarg);
                return 1;
            }
            break;
        case 'y':
            yes = true;
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        default:
            usage(argv[0]);
            return 1;
        }
    }

    if (optind < argc) {
        fprintf(stderr, "unexpected argument: %s\n", argv[optind]);
        return 1;
    }

    if (mb <= 0 || hold <= 0) {
        fprintf(stderr, "mb and hold must be positive\n");
        return 1;
    }

    require_root();
    require_enable();
    confirm_action("trigger global OOM", yes);

    return oom_global((size_t)mb, hold);
}
