#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <getopt.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/prctl.h>

#define ENV_ENABLE "FAULT_INJECTOR_ENABLE"
#define CGROUP_V1_BASE "/sys/fs/cgroup/memory"
#define DEFAULT_OOM_MB 2048
#define DEFAULT_OOM_LIMIT_MB 512
#define DEFAULT_HOLD_SEC 60
#define COUNTDOWN_SEC 5

static void usage(const char *prog)
{
    fprintf(stderr,
        "Usage:\n"
        "  %s [--mb N] [--limit-mb N] [--global] [--hold S] [--yes] [--no-wait] [--expect-host NAME]\n"
        "  %s memhog <mb>\n"
        "\n"
        "Default mode uses cgroup v1 memory controller at %s.\n"
        "Use --global for global OOM (test VM only).\n"
        "Destructive actions require %s=1 and --yes (or typing YES).\n",
        prog, prog, CGROUP_V1_BASE, ENV_ENABLE);
}

static void die(const char *msg)
{
    fprintf(stderr, "%s: %s\n", msg, strerror(errno));
    exit(1);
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

static void require_host(const char *expected)
{
    char host[256];

    if (expected == NULL) {
        return;
    }
    if (gethostname(host, sizeof(host)) != 0) {
        die("gethostname");
    }
    host[sizeof(host) - 1] = '\0';
    if (strcmp(host, expected) != 0) {
        fprintf(stderr, "host mismatch: current=%s expected=%s\n", host, expected);
        exit(1);
    }
}

static void confirm_action(const char *what, int yes, int no_wait)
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

    if (!no_wait) {
        for (int i = COUNTDOWN_SEC; i > 0; i--) {
            fprintf(stderr, "%s in %d second(s)...\n", what, i);
            sleep(1);
        }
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

static int cgroup_v1_available(void)
{
    return access("/sys/fs/cgroup/memory/memory.limit_in_bytes", W_OK) == 0;
}

static int oom_cgroup_v1(size_t mb, size_t limit_mb, int hold_sec)
{
    char dir[PATH_MAX];
    char path[PATH_MAX];
    char value[64];
    unsigned long long limit_bytes = (unsigned long long)limit_mb * 1024ULL * 1024ULL;
    int pipefd[2];
    pid_t pid;

    snprintf(dir, sizeof(dir), CGROUP_V1_BASE "/oom_injector_XXXXXX");
    if (mkdtemp(dir) == NULL) {
        fprintf(stderr, "mkdtemp %s failed: %s\n", dir, strerror(errno));
        return 1;
    }

    snprintf(path, sizeof(path), "%s/memory.limit_in_bytes", dir);
    snprintf(value, sizeof(value), "%llu", limit_bytes);
    if (write_file(path, value) != 0) {
        fprintf(stderr, "write %s failed: %s\n", path, strerror(errno));
        rmdir(dir);
        return 1;
    }

    snprintf(path, sizeof(path), "%s/memory.memsw.limit_in_bytes", dir);
    if (access(path, F_OK) == 0) {
        if (write_file(path, value) != 0) {
            fprintf(stderr, "warning: write %s failed: %s\n", path, strerror(errno));
        }
    } else {
        fprintf(stderr, "warning: memory.memsw.limit_in_bytes not found; swap may delay OOM\n");
    }

    if (pipe(pipefd) != 0) {
        perror("pipe");
        rmdir(dir);
        return 1;
    }

    pid = fork();
    if (pid < 0) {
        perror("fork");
        close(pipefd[0]);
        close(pipefd[1]);
        rmdir(dir);
        return 1;
    }

    if (pid == 0) {
        char c;

        close(pipefd[1]);
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
            perror("prctl");
            _exit(3);
        }
        if (read(pipefd[0], &c, 1) != 1) {
            _exit(3);
        }
        close(pipefd[0]);
        write_file("/proc/self/oom_score_adj", "1000");
        memhog(mb);
        _exit(0);
    }

    close(pipefd[0]);
    snprintf(path, sizeof(path), "%s/cgroup.procs", dir);
    snprintf(value, sizeof(value), "%d", (int)pid);
    if (write_file(path, value) != 0) {
        fprintf(stderr, "write %s failed: %s\n", path, strerror(errno));
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        close(pipefd[1]);
        rmdir(dir);
        return 1;
    }

    if (write(pipefd[1], "x", 1) != 1) {
        perror("write pipe");
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        close(pipefd[1]);
        rmdir(dir);
        return 1;
    }
    close(pipefd[1]);

    fprintf(stderr, "started memhog pid=%d in cgroup v1 %s, limit=%zuM, mb=%zu\n",
            (int)pid, dir, limit_mb, mb);
    int status = wait_child(pid, hold_sec);
    report_child(status);

    if (rmdir(dir) != 0) {
        fprintf(stderr, "warning: rmdir %s failed: %s\n", dir, strerror(errno));
    }
    return 0;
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
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "memhog") == 0) {
        require_root();
        require_enable();

        int mb = (argc >= 3) ? atoi(argv[2]) : DEFAULT_OOM_MB;
        if (mb <= 0) {
            fprintf(stderr, "invalid mb: %s\n", argc >= 3 ? argv[2] : "");
            return 1;
        }
        memhog((size_t)mb);
        return 0;
    }

    int mb = DEFAULT_OOM_MB;
    int limit_mb = DEFAULT_OOM_LIMIT_MB;
    int hold = DEFAULT_HOLD_SEC;
    int global_flag = 0;
    int yes = 0;
    int no_wait = 0;
    const char *expect_host = NULL;

    static struct option long_opts[] = {
        {"mb", required_argument, NULL, 'm'},
        {"limit-mb", required_argument, NULL, 'l'},
        {"global", no_argument, NULL, 'g'},
        {"hold", required_argument, NULL, 'H'},
        {"yes", no_argument, NULL, 'y'},
        {"no-wait", no_argument, NULL, 'N'},
        {"expect-host", required_argument, NULL, 'E'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'm':
            mb = atoi(optarg);
            break;
        case 'l':
            limit_mb = atoi(optarg);
            break;
        case 'g':
            global_flag = 1;
            break;
        case 'H':
            hold = atoi(optarg);
            break;
        case 'y':
            yes = 1;
            break;
        case 'N':
            no_wait = 1;
            break;
        case 'E':
            expect_host = optarg;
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

    if (mb <= 0 || limit_mb <= 0 || hold <= 0) {
        fprintf(stderr, "mb, limit-mb and hold must be positive\n");
        return 1;
    }

    require_root();
    require_host(expect_host);
    require_enable();
    confirm_action(global_flag ? "trigger global OOM" : "trigger cgroup v1 OOM", yes, no_wait);

    if (global_flag) {
        return oom_global((size_t)mb, hold);
    }

    if (cgroup_v1_available()) {
        return oom_cgroup_v1((size_t)mb, (size_t)limit_mb, hold);
    }

    fprintf(stderr, "cgroup v1 memory controller is not writable: /sys/fs/cgroup/memory/memory.limit_in_bytes\n");
    fprintf(stderr, "use --global in a test VM, or systemd-run with the memhog helper.\n");
    return 1;
}
