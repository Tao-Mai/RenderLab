import ctypes
from ctypes import wintypes
from threading import get_native_id

import slangpy as spy


kGetWorkArea = 0x0030  # SPI_GETWORKAREA
kAllQueueInput = 0x1CFF  # QS_ALLINPUT
kWaitForAvailableInput = 0x0004  # MWMO_INPUTAVAILABLE
kInfiniteWait = 0xFFFFFFFF  # INFINITE
kWaitFailed = 0xFFFFFFFF  # WAIT_FAILED

user32 = ctypes.WinDLL("user32", use_last_error=True)
imm32 = ctypes.WinDLL("imm32", use_last_error=True)

WindowCallback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.EnumThreadWindows.argtypes = (wintypes.DWORD, WindowCallback, wintypes.LPARAM)
user32.IsWindowVisible.argtypes = (wintypes.HWND,)
user32.IsIconic.argtypes = (wintypes.HWND,)
user32.IsIconic.restype = wintypes.BOOL
user32.MsgWaitForMultipleObjectsEx.argtypes = (
    wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE), wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
)
user32.MsgWaitForMultipleObjectsEx.restype = wintypes.DWORD
user32.GetWindowRect.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.RECT))
user32.SystemParametersInfoW.argtypes = (wintypes.UINT, wintypes.UINT, wintypes.LPVOID, wintypes.UINT)
imm32.ImmAssociateContext.argtypes = (wintypes.HWND, wintypes.HANDLE)
imm32.ImmAssociateContext.restype = wintypes.HANDLE


def visibleThreadWindows() -> set[int]:
    handles = set()

    @WindowCallback
    def collect(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            handles.add(hwnd)
        return True

    user32.EnumThreadWindows(get_native_id(), collect, 0)
    return handles


class EditorWindow(spy.Window):
    def __init__(self, width: int, height: int, title: str):
        # SlangPy 0.43.1 doesn't expose the HWND in Python. Identify the window
        # created on this thread even if another window has the same title.
        existing = visibleThreadWindows()
        super().__init__(width, height, title, resizable=False)

        created = visibleThreadWindows() - existing
        if len(created) != 1:
            raise RuntimeError(f"Expected one new editor window, found {len(created)}")
        self.hwnd = created.pop()

        self.centerOnPrimaryMonitor()
        self.previousIme = imm32.ImmAssociateContext(self.hwnd, None)

    @property
    def minimized(self) -> bool:
        return bool(user32.IsIconic(self.hwnd))

    @staticmethod
    def waitForEvents():
        result = user32.MsgWaitForMultipleObjectsEx(0, None, kInfiniteWait, kAllQueueInput, kWaitForAvailableInput)
        if result == kWaitFailed:
            raise ctypes.WinError(ctypes.get_last_error())

    def centerOnPrimaryMonitor(self):
        work = wintypes.RECT()
        frame = wintypes.RECT()
        if not user32.SystemParametersInfoW(kGetWorkArea, 0, ctypes.byref(work), 0):
            raise ctypes.WinError(ctypes.get_last_error())
        if not user32.GetWindowRect(self.hwnd, ctypes.byref(frame)):
            raise ctypes.WinError(ctypes.get_last_error())

        # Window.position is the client origin. Shift it by the distance
        # between the outer frame's center and the work area's center.
        dx = (work.left + work.right - frame.left - frame.right) // 2
        dy = (work.top + work.bottom - frame.top - frame.bottom) // 2
        self.position += spy.int2(dx, dy)

    def restoreInputContext(self):
        if self.previousIme:
            imm32.ImmAssociateContext(self.hwnd, self.previousIme)
            self.previousIme = None
