/*
 * Feather Linux - PID 1 init
 *
 * 极简 init：
 *   1. 挂载 devtmpfs / proc / sysfs / devpts / tmpfs
 *   2. 设置主机名、控制台、基础环境变量
 *   3. 通过信号接管 poweroff / reboot（BusyBox 非 PID1 时会向 init 发信号）
 *   4. 循环拉起 BusyBox 登录 shell（/etc/profile 负责打印欢迎信息）
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void say(const char *s)
{
    ssize_t r = write(1, s, strlen(s));
    (void)r;
}

static void do_poweroff(int sig)
{
    (void)sig;
    sync();
    reboot(RB_POWER_OFF);
    reboot(RB_HALT_SYSTEM);
    for (;;) pause();
}

static void do_reboot(int sig)
{
    (void)sig;
    sync();
    reboot(RB_AUTOBOOT);
    reboot(RB_HALT_SYSTEM);
    for (;;) pause();
}

static void setup_console(void)
{
    int fd = open("/dev/console", O_RDWR);
    if (fd >= 0) {
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2) close(fd);
    }
}

/* 后台启动网络初始化脚本：加载网卡模块 + DHCP，日志写到 /tmp/net.log */
static void start_netup(void)
{
    pid_t p = fork();
    if (p == 0) {
        setsid();
        int nullfd = open("/dev/null", O_RDONLY);
        if (nullfd >= 0) { dup2(nullfd, 0); if (nullfd > 0) close(nullfd); }
        int logfd = open("/tmp/net.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (logfd >= 0) { dup2(logfd, 1); dup2(logfd, 2); if (logfd > 2) close(logfd); }
        execl("/bin/netup", "netup", (char *)NULL);
        _exit(127);
    }
}

static void on_sigchld(int sig)
{
    (void)sig;
    int st;
    while (waitpid(-1, &st, WNOHANG) > 0)
        ;
}

static void mount_all(void)
{
    mkdir("/dev", 0755);
    mkdir("/proc", 0755);
    mkdir("/sys", 0755);
    mkdir("/tmp", 01777);
    mkdir("/run", 0755);

    mount("devtmpfs", "/dev", "devtmpfs", 0, "mode=0755");
    mkdir("/dev/pts", 0755);
    setup_console();

    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mount("devpts", "/dev/pts", "devpts", 0, "mode=0620,ptmxmode=0666");
    mount("tmpfs", "/tmp", "tmpfs", 0, "mode=1777");
    mount("tmpfs", "/run", "tmpfs", 0, "mode=0755");
}

int main(void)
{
    mount_all();
    setup_console();

    /* 让 PID 1 成为新会话的首进程并取得控制终端（/dev/console），
       这样子进程 shell 才能开启 job control（Ctrl-C / 前后台切换） */
    if (setsid() < 0)
        say("[init] setsid failed\n");
    setup_console();
    if (ioctl(0, TIOCSCTTY, 0) != 0)
        say("[init] TIOCSCTTY failed\n");

    if (sethostname("feather", 7) != 0)
        say("[init] sethostname failed\n");

    setenv("HOME", "/root", 1);
    setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);
    setenv("TERM", "linux", 1);

    /* BusyBox 的 halt/poweroff 向 PID 1 发 SIGUSR1，reboot 发 SIGTERM，poweroff 发 SIGUSR2 */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = do_poweroff;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = do_poweroff;
    sigaction(SIGUSR2, &sa, NULL);
    sa.sa_handler = do_reboot;
    sigaction(SIGTERM, &sa, NULL);

    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    /* 回收 netup 等后台子进程；waitpid(pid) 仍可正常等具体子进程 */
    struct sigaction sc;
    memset(&sc, 0, sizeof sc);
    sc.sa_handler = on_sigchld;
    sc.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sc, NULL);

    start_netup();

    for (;;) {
        pid_t pid = fork();
        if (pid == 0) {
            /* 子进程留在 PID 1 的会话里（内核已把 /dev/console 设为控制终端） */
            setup_console();
            execl("/bin/sh", "-sh", (char *)NULL);
            say("[init] cannot start /bin/sh\n");
            _exit(127);
        }
        if (pid < 0) {
            sleep(1);
            continue;
        }
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
            ;
        say("\n[init] shell exited - respawning login shell...\n");
        sleep(1);
    }
    return 0;
}