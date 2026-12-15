"""Send native file drops to the frontend window and verify the resulting saves."""
import ctypes
from ctypes import wintypes
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import time


def win32_function(dll, name, result, *args):
    function = getattr(dll, name)
    function.restype = result
    function.argtypes = args
    return function


user32 = ctypes.WinDLL('user32', use_last_error=True)
kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
window_callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
enum_windows = win32_function(user32, 'EnumWindows', wintypes.BOOL, window_callback, wintypes.LPARAM)
get_pid = win32_function(user32, 'GetWindowThreadProcessId', wintypes.DWORD,
                         wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
get_style = win32_function(user32, 'GetWindowLongW', wintypes.LONG, wintypes.HWND, ctypes.c_int)
post_message = win32_function(user32, 'PostMessageW', wintypes.BOOL,
                              wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
alloc = win32_function(kernel32, 'GlobalAlloc', wintypes.HGLOBAL, wintypes.UINT, ctypes.c_size_t)
lock = win32_function(kernel32, 'GlobalLock', ctypes.c_void_p, wintypes.HGLOBAL)
unlock = win32_function(kernel32, 'GlobalUnlock', wintypes.BOOL, wintypes.HGLOBAL)
free = win32_function(kernel32, 'GlobalFree', wintypes.HGLOBAL, wintypes.HGLOBAL)


def wait_for_drop_window(process):
    windows = []

    @window_callback
    def find_window(window, unused):
        pid = wintypes.DWORD()
        get_pid(window, ctypes.byref(pid))
        if pid.value == process.pid and get_style(window, -20) & 0x10:  # GWL_EXSTYLE, WS_EX_ACCEPTFILES
            windows.append(window)
        return True

    deadline = time.monotonic() + 10
    while process.poll() is None and time.monotonic() < deadline:
        enum_windows(find_window, 0)
        if windows:
            return windows[0]
        time.sleep(0.02)
    raise AssertionError('Frontend window did not start accepting files')


def drop_files(window, paths):
    # A DROPFILES header followed by a double-NUL-terminated UTF-16 filename list.
    filenames = ('\0'.join(map(str, paths)) + '\0\0').encode('utf-16-le')
    data = struct.pack('<IiiII', 20, 0, 0, 0, 1) + filenames
    handle = alloc(0x0002, len(data))  # GMEM_MOVEABLE
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    address = lock(handle)
    if address:
        ctypes.memmove(address, data, len(data))
        unlock(handle)
        if post_message(window, 0x0233, handle, 0):  # WM_DROPFILES
            return  # The receiving window releases the drop handle.
    error = ctypes.get_last_error()
    free(handle)
    raise ctypes.WinError(error)


def run_drop(exe, paths, *args, remove=None):
    process = subprocess.Popen([str(exe), '--hidden', '--no-audio', '--frames', '60', *args],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                               encoding='utf-8', errors='replace')
    try:
        window = wait_for_drop_window(process)
        if remove:
            remove.unlink()
        drop_files(window, paths)
        output, errors = process.communicate(timeout=15)
        assert process.returncode == 0, output + errors
        assert 'Loaded Native fixture' in output, output + errors
        return output
    finally:
        if process.poll() is None:
            process.kill()
            process.communicate()


app, fixture, build = (pathlib.Path(value).resolve() for value in sys.argv[1:])
with tempfile.TemporaryDirectory(dir=build) as scratch:
    root = pathlib.Path(scratch)
    exe = root / app.name
    shutil.copyfile(app, exe)
    discovered = root / 'discovered.dll'
    shutil.copyfile(fixture, discovered)
    external = root / 'external'
    external.mkdir()
    core = external / 'active.dll'
    shutil.copyfile(fixture, core)
    rom = external / 'Dropped ROM \u00e9.BIN'
    rom.write_bytes(b'fixture content')
    folder = external / 'folder.bin'
    folder.mkdir()

    output = run_drop(exe, [folder, rom])
    assert 'Cannot use dropped file' in output and folder.name in output, output
    assert (root / 'saves' / discovered.stem / (rom.stem + '.srm')).is_file()

    output = run_drop(exe, [rom], '--core', str(core))
    assert output.count('Loaded Native fixture') == 2, output
    assert (root / 'saves' / core.stem / (rom.stem + '.srm')).is_file()

    missing = external / 'missing.dll'
    output = run_drop(exe, [missing, core], remove=discovered)
    assert 'Cannot use dropped file' in output and missing.name in output, output
    assert 'no-content.srm' in output, output

    paired = external / 'paired.bin'
    paired.write_bytes(b'fixture content')
    run_drop(exe, [paired, core])
    assert (root / 'saves' / core.stem / (paired.stem + '.srm')).is_file()

print('PASS native ROM drops, active core preference, missing files, stale core paths and paired drops')
