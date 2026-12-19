/**
 * \file process.cpp
 * \brief Windows child process layer: CreateProcessW, pipes and process trees.
 */
#include "platform/process.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <cstring>
#include <string>
#include <vector>

/**
 * \brief Convert a UTF-8 string to UTF-16.
 */
static std::wstring w_from_utf8(const char *s) {
    if (!s || !*s) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

/**
 * \brief Append one argv item to a Windows command line with MSVCRT quoting.
 */
static void append_arg(std::wstring &cmd, const std::wstring &arg) {
    if (!cmd.empty()) cmd.push_back(L' ');
    bool quote = arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring::npos;
    if (!quote) {
        cmd += arg;
        return;
    }
    cmd.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            backslashes++;
        } else if (ch == L'"') {
            cmd.append(backslashes * 2 + 1, L'\\');
            cmd.push_back(L'"');
            backslashes = 0;
        } else {
            cmd.append(backslashes, L'\\');
            backslashes = 0;
            cmd.push_back(ch);
        }
    }
    cmd.append(backslashes * 2, L'\\');
    cmd.push_back(L'"');
}

/**
 * \brief Spawn a child with CreateProcessW and optional output capture.
 *
 * stdout and stderr go to one anonymous pipe when capture is true, or to
 * the null device otherwise. CREATE_NO_WINDOW keeps console children from
 * flashing a console window in the GUI app.
 */
bool proc_spawn(const char *const *argv, bool capture, child_proc *out) {
    memset(out, 0, sizeof *out);
    if (!argv || !argv[0]) return false;

    std::wstring cmd;
    for (int i = 0; argv[i]; i++) append_arg(cmd, w_from_utf8(argv[i]));

    SECURITY_ATTRIBUTES sa{ sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
    HANDLE read_h = NULL;
    HANDLE write_h = NULL;
    if (capture) {
        if (!CreatePipe(&read_h, &write_h, &sa, 0)) return false;
        SetHandleInformation(read_h, HANDLE_FLAG_INHERIT, 0);
    }
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, 0, NULL);
    if (nul == INVALID_HANDLE_VALUE) {
        if (read_h) CloseHandle(read_h);
        if (write_h) CloseHandle(write_h);
        return false;
    }

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = capture ? write_h : nul;
    si.hStdError = capture ? write_h : nul;

    PROCESS_INFORMATION pi{};
    DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
    BOOL ok = CreateProcessW(NULL, cmd.data(), NULL, NULL, TRUE, flags,
                             NULL, NULL, &si, &pi);
    CloseHandle(nul);
    if (write_h) CloseHandle(write_h);
    if (!ok) {
        if (read_h) CloseHandle(read_h);
        return false;
    }
    CloseHandle(pi.hThread);
    out->pid = (long long)pi.dwProcessId;
    out->os_handle = pi.hProcess;
    out->io = (intptr_t)read_h;
    return true;
}

/**
 * \brief Read ready bytes from the pipe without blocking.
 */
int proc_read(child_proc *c, char *buf, int cap) {
    if (!c->io) return -1;
    HANDLE h = (HANDLE)c->io;
    DWORD avail = 0;
    if (!PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL)) return -1;
    if (avail == 0) return 0;
    DWORD want = avail < (DWORD)cap ? avail : (DWORD)cap;
    DWORD got = 0;
    if (!ReadFile(h, buf, want, &got, NULL)) return -1;
    return got > 0 ? (int)got : 0;
}

/**
 * \brief Check for exit without blocking and close the process handle.
 */
bool proc_reap(child_proc *c, int *exit_code) {
    if (!c->os_handle) return false;
    HANDLE h = (HANDLE)c->os_handle;
    if (WaitForSingleObject(h, 0) != WAIT_OBJECT_0) return false;
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    c->os_handle = NULL;
    *exit_code = (int)code;
    return true;
}

/**
 * \brief Collect direct child process ids of pid.
 */
static std::vector<DWORD> child_processes(DWORD pid) {
    std::vector<DWORD> kids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return kids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ParentProcessID == pid) kids.push_back(pe.th32ProcessID);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return kids;
}

/**
 * \brief Suspend or resume every thread of a process tree, deepest first.
 */
static void set_suspended(DWORD pid, bool suspend, int depth) {
    if (depth > 8) return;
    for (DWORD kid : child_processes(pid)) set_suspended(kid, suspend, depth + 1);

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            HANDLE th = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
            if (!th) continue;
            if (suspend) SuspendThread(th);
            else ResumeThread(th);
            CloseHandle(th);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
}

/**
 * \brief Terminate a process tree, children first.
 */
static void terminate_tree(DWORD pid, int depth) {
    if (depth > 8) return;
    for (DWORD kid : child_processes(pid)) terminate_tree(kid, depth + 1);
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (h) {
        TerminateProcess(h, 1);
        CloseHandle(h);
    }
}

/**
 * \brief Apply stop, continue or kill to a process tree.
 */
void proc_signal(child_proc *c, proc_action sig) {
    if (c->pid <= 0) return;
    DWORD pid = (DWORD)c->pid;
    if (sig == PROC_KILL) terminate_tree(pid, 0);
    else set_suspended(pid, sig == PROC_STOP, 0);
}

/**
 * \brief Close the output pipe and any remaining process handle.
 */
void proc_close(child_proc *c) {
    if (c->io) CloseHandle((HANDLE)c->io);
    if (c->os_handle) CloseHandle((HANDLE)c->os_handle);
    c->io = 0;
    c->os_handle = NULL;
    c->pid = 0;
}
