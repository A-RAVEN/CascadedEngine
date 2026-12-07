"""Observe display and foreground events for a suspended tester's Windows job."""
import ctypes
from ctypes import wintypes as w
import threading

user = ctypes.WinDLL("user32", use_last_error=True)
kernel = ctypes.WinDLL("kernel32", use_last_error=True)


def bind(lib, name, result, *args):
    fn = getattr(lib, name)
    fn.restype, fn.argtypes = result, args
    return fn


callback_type = ctypes.WINFUNCTYPE(None, w.HANDLE, w.DWORD, w.HWND, w.LONG, w.LONG, w.DWORD, w.DWORD)
set_hook = bind(user, "SetWinEventHook", w.HANDLE, w.DWORD, w.DWORD, w.HANDLE,
                callback_type, w.DWORD, w.DWORD, w.DWORD)
unhook = bind(user, "UnhookWinEvent", w.BOOL, w.HANDLE)
window_thread = bind(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, ctypes.POINTER(w.DWORD))
ancestor = bind(user, "GetAncestor", w.HWND, w.HWND, w.UINT)
peek = bind(user, "PeekMessageW", w.BOOL, ctypes.POINTER(w.MSG), w.HWND, w.UINT, w.UINT, w.UINT)
wait_input = bind(user, "MsgWaitForMultipleObjects", w.DWORD, w.DWORD, w.LPVOID, w.BOOL, w.DWORD, w.DWORD)
open_process = bind(kernel, "OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
open_thread = bind(kernel, "OpenThread", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
thread_pid = bind(kernel, "GetProcessIdOfThread", w.DWORD, w.HANDLE)
in_job = bind(kernel, "IsProcessInJob", w.BOOL, w.HANDLE, w.HANDLE, ctypes.POINTER(w.BOOL))
close = bind(kernel, "CloseHandle", w.BOOL, w.HANDLE)

FOREGROUND = 3
SHOW = 0x8002


class WindowWatch:
    def __init__(self, job, root_pid, root_tid, fail):
        self.job, self.root_pid, self.root_tid = job, root_pid, root_tid
        self.fail = fail
        self.ready = threading.Event()
        self.stop = threading.Event()
        self.error = None
        self.thread = threading.Thread(target=self.observe)

    def __enter__(self):
        self.thread.start()
        self.ready.wait()
        if self.error:
            self.thread.join()
            raise self.error
        return self

    def __exit__(self, *_):
        self.stop.set()
        self.thread.join()

    def on_event(self, hook, event, hwnd, obj, child, tid, when):
        if not hwnd or obj or child:
            return
        # Ignore child controls. An HWND can already be destroyed when SHOW is delivered.
        root = ancestor(hwnd, 2)
        if root and root != hwnd:
            return
        pid = w.DWORD()
        window_thread(hwnd, ctypes.byref(pid))
        if not pid.value and tid == self.root_tid:
            pid.value = self.root_pid
        if not pid.value:
            thread = open_thread(0x0800, False, tid)
            if thread:
                try:
                    pid.value = thread_pid(thread)
                finally:
                    close(thread)
        if pid.value != self.root_pid:
            process = open_process(0x1000, False, pid.value)
            if not process:
                return
            try:
                belongs = w.BOOL()
                if not in_job(process, self.job, ctypes.byref(belongs)) or not belongs:
                    return
            finally:
                close(process)
        kind = "show" if event == SHOW else "foreground"
        self.fail(f"window-{kind} pid={pid.value} hwnd=0x{hwnd:x}")

    def observe(self):
        hooks = []
        callback = callback_type(self.on_event)
        try:
            for event in (SHOW, FOREGROUND):
                handle = set_hook(event, event, None, callback, 0, 0, 0)
                if not handle:
                    raise ctypes.WinError(ctypes.get_last_error())
                hooks.append(handle)
            self.ready.set()
            msg = w.MSG()
            while True:
                # PeekMessage delivers out-of-context WinEvents on the installing thread.
                while peek(ctypes.byref(msg), None, 0, 0, 1):
                    pass
                if self.stop.is_set():
                    break
                wait_input(0, None, False, 10, 0x04FF)
        except Exception as exc:
            self.error = exc
            self.fail(f"window-observer: {exc}")
        finally:
            for handle in hooks:
                unhook(handle)
            self.ready.set()
