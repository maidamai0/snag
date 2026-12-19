/**
 * \file process.h
 * \brief Spawn, read and control child processes on any supported platform.
 *
 * Unix implementation: fork/execvp, pipes and process groups.
 * Windows implementation: CreateProcessW, anonymous pipes and process trees.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * \brief Action sent to a child process tree.
 */
typedef enum {
    PROC_STOP,      /**< suspend the child and every descendant */
    PROC_CONT,      /**< resume the child and every descendant */
    PROC_KILL       /**< terminate the child and every descendant */
} proc_action;

/**
 * \brief One spawned child process and its optional output pipe.
 *
 * All fields are owned by the platform layer. Treat them as opaque; only
 * check `pid` to know whether the slot is busy.
 */
typedef struct {
    long long pid;      /**< operating-system process id, 0 when unused */
    intptr_t io;        /**< read fd on Unix, pipe HANDLE on Windows, 0 when none */
    void *os_handle;    /**< process HANDLE on Windows, NULL elsewhere */
} child_proc;

/**
 * \brief Start a child process from an argv vector.
 *
 * argv must be NULL terminated. When capture is true, merged stdout and
 * stderr are read through proc_read(). Otherwise the child output goes to
 * the null device.
 *
 * \param argv command and arguments, UTF-8 on every platform
 * \param capture true to capture merged stdout/stderr
 * \param out receives the process id and pipe handle
 * \return false when the process could not be created
 */
bool proc_spawn(const char *const *argv, bool capture, child_proc *out);

/**
 * \brief Read available output without blocking.
 *
 * \param c child returned by proc_spawn()
 * \param buf destination buffer
 * \param cap capacity of buf
 * \return bytes read (> 0), 0 when nothing is ready, or -1 at end of stream
 */
int proc_read(child_proc *c, char *buf, int cap);

/**
 * \brief Check whether the child has exited without blocking.
 *
 * \param c child returned by proc_spawn()
 * \param exit_code receives the exit code when the function returns true
 * \return true when the child has exited and was reaped
 */
bool proc_reap(child_proc *c, int *exit_code);

/**
 * \brief Send stop, continue or kill to the child's whole process tree.
 *
 * \param c child returned by proc_spawn(); pid 0 is a no-op
 * \param sig action to apply
 */
void proc_signal(child_proc *c, proc_action sig);

/**
 * \brief Close the pipe and release platform resources for one child.
 *
 * Does not kill a still-running child; call proc_signal(PROC_KILL) first.
 *
 * \param c child to release; pid becomes 0
 */
void proc_close(child_proc *c);
