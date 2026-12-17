"""Start a suspended editor in a private kill-on-close Job, then resume it."""
import _winapi
import ctypes as c
from ctypes import wintypes as w
import msvcrt
import os
import socket
import subprocess

from run_gpu_regression import (ExtendedJobLimits, assign_job, create_job, resume,
                                set_job_limits)
from gpu_window_watch import bind, user, window_thread

post = bind(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
tcp_table = bind(c.WinDLL("iphlpapi"), "GetExtendedTcpTable", w.DWORD, w.LPVOID, c.POINTER(w.DWORD),
                 w.BOOL, w.ULONG, w.ULONG, w.ULONG)


def owner(hwnd):
    pid = w.DWORD()
    window_thread(hwnd, c.byref(pid))
    return pid.value


def close_window(hwnd):
    if not post(hwnd, 0x0010, 0, 0):
        raise c.WinError(c.get_last_error())


def listeners(port):
    # TCP_TABLE_OWNER_PID_LISTENER. Each row is all DWORDs, including the IPv6 addresses.
    for family, width, offset in ((socket.AF_INET, 6, 2), (socket.AF_INET6, 14, 5)):
        size = w.DWORD()
        for _ in range(4):
            data = c.create_string_buffer(size.value) if size.value else None
            rc = tcp_table(data, c.byref(size), False, family, 3, 0)
            if rc == 122:  # table has grown
                continue
            if rc:
                raise c.WinError(rc)
            rows = (w.DWORD * (len(data)//4)).from_buffer(data)
            for i in range(rows[0]):
                base = 1 + width*i
                if socket.ntohs(rows[base+offset] & 65535) == port:
                    yield rows[base+width-1]
            break
        else:
            raise RuntimeError("Cannot read TCP listeners")


class Child:
    def __init__(self, process, pid):
        self.process = process
        self.pid = pid

    def poll(self):
        if _winapi.WaitForSingleObject(self.process, 0) == _winapi.WAIT_TIMEOUT:
            return None
        return _winapi.GetExitCodeProcess(self.process)


class Job:
    def __enter__(self):
        self.children = []
        self.job = create_job(None, None)
        if not self.job:
            raise c.WinError(c.get_last_error())
        limits = ExtendedJobLimits()
        limits.basic.flags = 0x2000
        if not set_job_limits(self.job, 9, c.byref(limits), c.sizeof(limits)):
            error = c.WinError(c.get_last_error())
            _winapi.CloseHandle(self.job)
            raise error
        return self

    def start(self, argv, env, cwd, log):
        with open(os.devnull, "rb") as stdin, log.open("xb") as stream:
            si = subprocess.STARTUPINFO()
            si.dwFlags = subprocess.STARTF_USESTDHANDLES
            si.hStdInput = msvcrt.get_osfhandle(stdin.fileno())
            si.hStdOutput = si.hStdError = msvcrt.get_osfhandle(stream.fileno())
            handles = [si.hStdInput, si.hStdOutput]
            si.lpAttributeList = {"handle_list": handles}
            # Both handles are private to this block and closed before returning.
            for h in handles:
                os.set_handle_inheritable(h, True)
            proc = thread = None
            try:
                proc, thread, pid, _ = _winapi.CreateProcess(
                    str(argv[0]), subprocess.list2cmdline(argv), None, None, True,
                    4 | subprocess.CREATE_NO_WINDOW, env, str(cwd), si)
                if not assign_job(self.job, proc):
                    raise c.WinError(c.get_last_error())
                child = Child(proc, pid)
                self.children.append(child)
                if resume(thread) == 0xffffffff:
                    raise c.WinError(c.get_last_error())
                return child
            except BaseException:
                # Until assignment succeeds, closing the job cannot kill a
                # suspended child. This also covers Ctrl+C during assignment.
                if proc is not None and not any(ch.process == proc for ch in self.children):
                    try:
                        _winapi.TerminateProcess(proc, 1)
                        _winapi.WaitForSingleObject(proc, 5000)
                    finally:
                        _winapi.CloseHandle(proc)
                raise
            finally:
                if thread is not None:
                    _winapi.CloseHandle(thread)

    def __exit__(self, *_):
        _winapi.CloseHandle(self.job)
        for child in self.children:
            _winapi.WaitForSingleObject(child.process, 5000)
            _winapi.CloseHandle(child.process)
