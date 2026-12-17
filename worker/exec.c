/*
 * exec.c - run one job's command with fork/exec, timeout and capture (M4).
 *
 * Phase 3: pipe() x2, fork(); the child chdir()s into the workdir, dup2()s
 * the pipes onto stdout/stderr and execs /bin/sh -c CMD. The parent polls
 * both pipes until EOF or the deadline, then waitpid()s. On timeout the
 * child's process group gets SIGKILL and the exit code is 124.
 */
#include "exec.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"

static long long now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Append up to the MAX_OUTPUT cap; extra bytes are dropped and flagged. */
static void append(uint8_t *buf, uint32_t *len, const uint8_t *src, size_t n,
                   uint8_t *flags, uint8_t trunc_flag)
{
    size_t room = MAX_OUTPUT - *len;

    if (n > room) {
        n = room;
        *flags |= trunc_flag;
    }
    memcpy(buf + *len, src, n);
    *len += (uint32_t)n;
}

static void kill_job(pid_t pid)
{
    kill(-pid, SIGKILL);   /* the whole group: sh and anything it started */
    kill(pid, SIGKILL);
}

void exec_result_free(exec_result_t *res)
{
    free(res->out);
    free(res->err);
    res->out = res->err = NULL;
    res->out_len = res->err_len = 0;
}

int exec_run(const char *cmd, int timeout_s, const char *workdir,
             exec_started_fn started, void *arg, exec_result_t *res)
{
    int out_pipe[2], err_pipe[2];
    struct pollfd fds[2];
    long long deadline;
    int open_fds = 2, timed_out = 0, status = 0;
    pid_t pid;

    memset(res, 0, sizeof *res);
    res->out = malloc(MAX_OUTPUT);
    res->err = malloc(MAX_OUTPUT);
    if (!res->out || !res->err) {
        exec_result_free(res);
        return -1;
    }

    if (pipe(out_pipe) != 0) {
        exec_result_free(res);
        return -1;
    }
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        exec_result_free(res);
        return -1;
    }

    pid = fork();
    if (pid < 0) {
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        exec_result_free(res);
        return -1;
    }

    if (pid == 0) {                                      /* ---- child ---- */
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        if (chdir(workdir) != 0) {
            perror("worker: chdir");
            _exit(127);
        }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        perror("worker: execl");
        _exit(127);
    }

    /* ---- parent ---- */
    setpgid(pid, pid);              /* also set here: avoids a race with kill */
    close(out_pipe[1]);
    close(err_pipe[1]);
    if (started)
        started(arg);

    fds[0].fd = out_pipe[0];
    fds[1].fd = err_pipe[0];
    fds[0].events = fds[1].events = POLLIN;
    deadline = now_ms() + (long long)timeout_s * 1000;

    /* Read both pipes until EOF on both, or the deadline. */
    while (open_fds > 0) {
        long long left = deadline - now_ms();
        int n;

        if (left <= 0) {
            timed_out = 1;
            break;
        }
        n = poll(fds, 2, left > 1000000 ? 1000000 : (int)left);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            break;
        for (int i = 0; i < 2; i++) {
            uint8_t buf[4096];
            ssize_t r;

            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            r = read(fds[i].fd, buf, sizeof buf);
            if (r < 0 && errno == EINTR)
                continue;
            if (r <= 0) {
                close(fds[i].fd);
                fds[i].fd = -1;
                open_fds--;
            } else if (i == 0) {
                append(res->out, &res->out_len, buf, (size_t)r,
                       &res->flags, RES_STDOUT_TRUNC);
            } else {
                append(res->err, &res->err_len, buf, (size_t)r,
                       &res->flags, RES_STDERR_TRUNC);
            }
        }
    }

    /* The command may close its pipes and keep running: still honour the
     * deadline while waiting for it to exit. */
    for (;;) {
        pid_t r;

        if (timed_out) {
            kill_job(pid);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
                ;
            break;
        }
        r = waitpid(pid, &status, WNOHANG);
        if (r == pid)
            break;
        if (r < 0 && errno != EINTR)
            break;
        if (now_ms() >= deadline) {
            timed_out = 1;
            continue;
        }
        {
            struct timespec ts = { 0, 10 * 1000000L };   /* 10 ms */
            nanosleep(&ts, NULL);
        }
    }

    for (int i = 0; i < 2; i++)
        if (fds[i].fd >= 0)
            close(fds[i].fd);

    if (timed_out) {
        res->exit_code = TIMEOUT_EXIT_CODE;
        res->flags |= RES_TIMED_OUT;
    } else if (WIFEXITED(status)) {
        res->exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        res->exit_code = 128 + WTERMSIG(status);
    } else {
        res->exit_code = 1;
    }
    return 0;
}
