/**
 * \file process.cpp
 * \brief Unix child process layer: fork, execvp, pipes and process groups.
 */
#include "platform/process.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/**
 * \brief Start a child process in its own process group.
 *
 * The process group lets proc_signal reach the child and everything it
 * spawns, such as aria2c started by yt-dlp.
 */
bool proc_spawn(const char *const *argv, bool capture, child_proc *out) {
    memset(out, 0, sizeof *out);
    if (!argv || !argv[0]) return false;

    int fds[2] = { -1, -1 };
    if (capture && pipe(fds) != 0) return false;

    pid_t pid = fork();
    if (pid < 0) {
        if (fds[0] >= 0) close(fds[0]);
        if (fds[1] >= 0) close(fds[1]);
        return false;
    }
    if (pid == 0) {
        /* child: only async-signal-safe calls between fork and exec */
        setpgid(0, 0);
        if (capture) {
            dup2(fds[1], STDOUT_FILENO);
            dup2(fds[1], STDERR_FILENO);
            close(fds[0]);
            close(fds[1]);
        } else {
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                close(devnull);
            }
        }
        execvp(argv[0], const_cast<char *const *>(argv));
        _exit(127);
    }

    /* A link edit can cancel immediately after spawn, before the child's
       setpgid runs. Establish the group from both sides of fork. */
    setpgid(pid, pid);
    if (capture) {
        close(fds[1]);
        fcntl(fds[0], F_SETFL, O_NONBLOCK);
        out->io = fds[0];
    }
    out->pid = (long long)pid;
    return true;
}

/**
 * \brief Read available bytes from the non-blocking pipe.
 */
int proc_read(child_proc *c, char *buf, int cap) {
    if (c->io <= 0) return -1;
    ssize_t got = read((int)c->io, buf, (size_t)cap);
    if (got > 0) return (int)got;
    if (got == 0) return -1;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    return -1;
}

/**
 * \brief Reap the child if it has exited, without blocking.
 */
bool proc_reap(child_proc *c, int *exit_code) {
    if (c->pid <= 0) return false;
    int status = 0;
    pid_t got = waitpid((pid_t)c->pid, &status, WNOHANG);
    if (got <= 0) return false;
    *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return true;
}

/**
 * \brief Signal the child's process group.
 */
void proc_signal(child_proc *c, proc_action sig) {
    if (c->pid <= 0) return;
    int signo = sig == PROC_KILL ? SIGKILL : sig == PROC_STOP ? SIGSTOP : SIGCONT;
    kill(-(pid_t)c->pid, signo);
}

/**
 * \brief Close the output pipe and clear the handle fields.
 */
void proc_close(child_proc *c) {
    if (c->io > 0) close((int)c->io);
    c->io = 0;
    c->os_handle = NULL;
    c->pid = 0;
}
