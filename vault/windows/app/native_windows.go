package main

import (
	"errors"
	"fmt"
	"runtime"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	user         = windows.NewLazySystemDLL("user32.dll")
	gdi          = windows.NewLazySystemDLL("gdi32.dll")
	wts          = windows.NewLazySystemDLL("wtsapi32.dll")
	createDialog = user.NewProc("CreateDialogParamW")
	dialogBox    = user.NewProc("DialogBoxParamW")
	endDialog    = user.NewProc("EndDialog")
	showWindow   = user.NewProc("ShowWindow")
	getItem      = user.NewProc("GetDlgItem")
	enableWindow = user.NewProc("EnableWindow")
	setText      = user.NewProc("SetWindowTextW")
	getText      = user.NewProc("GetWindowTextW")
	send         = user.NewProc("SendMessageW")
	post         = user.NewProc("PostMessageW")
	focus        = user.NewProc("SetFocus")
	instance     uintptr
)

func wide(s string) *uint16 {
	p, err := windows.UTF16PtrFromString(s)
	if err != nil {
		p, _ = windows.UTF16PtrFromString("Invalid text")
	}
	return p
}

func item(parent, id uintptr) uintptr {
	h, _, _ := getItem.Call(parent, id)
	return h
}

func label(parent, id uintptr, s string) {
	setText.Call(item(parent, id), uintptr(unsafe.Pointer(wide(s))))
}

func input(h uintptr) string {
	var buf [1025]uint16
	n, _, _ := getText.Call(h, uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)))
	text := windows.UTF16ToString(buf[:n])
	clear(buf[:])
	return text
}

func message(h uintptr, s string, flags uint32) bool {
	answer, _ := windows.MessageBox(windows.HWND(h), wide(s), wide("Prokyon"), flags)
	return answer == 6 // IDYES
}

func visible(h uintptr, show bool) {
	if show {
		showWindow.Call(h, 5)
	} else {
		showWindow.Call(h, 0)
	}
}

func enable(h uintptr, b bool) {
	if b {
		enableWindow.Call(h, 1)
	} else {
		enableWindow.Call(h, 0)
	}
}

func heading(h uintptr, points int32) uintptr {
	dpi, _, _ := user.NewProc("GetDpiForWindow").Call(h)
	size := -(points*int32(dpi) + 36) / 72
	face, _, _ := gdi.NewProc("CreateFontW").Call(uintptr(size), 0, 0, 0, 600, 0, 0, 0, 1, 0, 0, 5, 0, uintptr(unsafe.Pointer(wide("Segoe UI"))))
	if face != 0 {
		send.Call(h, 0x30, face, 1)
	}
	return face
}

// IFileOpenDialog and IShellItem, on the GUI's single-threaded COM apartment.
type fileDialog struct{ methods *[27]uintptr }
type shellItem struct{ methods *[8]uintptr }

func failed(hr uintptr) bool { return int32(hr) < 0 }

func pick(owner uintptr, title string, folder bool) (string, error) {
	clsid, _ := windows.GUIDFromString("{DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7}")
	iid, _ := windows.GUIDFromString("{D57C7288-D4AD-4768-BE02-9D969532D960}")
	var d *fileDialog
	hr, _, _ := windows.NewLazySystemDLL("ole32.dll").NewProc("CoCreateInstance").Call(
		uintptr(unsafe.Pointer(&clsid)), 0, 1, uintptr(unsafe.Pointer(&iid)), uintptr(unsafe.Pointer(&d)))
	if failed(hr) {
		return "", fmt.Errorf("Cannot open the Windows file picker (0x%08x).", uint32(hr))
	}
	self := uintptr(unsafe.Pointer(d))
	defer syscall.SyscallN(d.methods[2], self) // Release
	// NOCHANGEDIR, FORCEFILESYSTEM, PATHMUSTEXIST, FILEMUSTEXIST,
	// NODEREFERENCELINKS and DONTADDTORECENT.
	flags := uintptr(0x8 | 0x40 | 0x800 | 0x1000 | 0x100000 | 0x2000000)
	if folder {
		flags |= 0x20
	}
	bad := errors.New("Choose an existing local file or folder.")
	hr, _, _ = syscall.SyscallN(d.methods[9], self, flags) // SetOptions
	if failed(hr) {
		return "", bad
	}
	hr, _, _ = syscall.SyscallN(d.methods[17], self, uintptr(unsafe.Pointer(wide(title)))) // SetTitle
	if failed(hr) {
		return "", bad
	}
	ui.picker = d
	hr, _, _ = syscall.SyscallN(d.methods[3], self, owner) // Show
	ui.picker = nil
	if uint32(hr) == 0x800704c7 {
		return "", nil
	} // Cancel
	if failed(hr) {
		return "", bad
	}
	var si *shellItem
	hr, _, _ = syscall.SyscallN(d.methods[20], self, uintptr(unsafe.Pointer(&si))) // GetResult
	if failed(hr) {
		return "", bad
	}
	defer syscall.SyscallN(si.methods[2], uintptr(unsafe.Pointer(si)))
	var path *uint16
	hr, _, _ = syscall.SyscallN(si.methods[5], uintptr(unsafe.Pointer(si)), 0x80058000, uintptr(unsafe.Pointer(&path))) // SIGDN_FILESYSPATH
	if failed(hr) {
		return "", bad
	}
	defer windows.CoTaskMemFree(unsafe.Pointer(path))
	return windows.UTF16PtrToString(path), nil
}

func cancelPicker() {
	if d := ui.picker; d != nil {
		syscall.SyscallN(d.methods[23], uintptr(unsafe.Pointer(d)), 0x800704c7) // IFileDialog::Close
	}
}

type msg struct {
	hwnd           uintptr
	code           uint32
	wparam, lparam uintptr
	time           uint32
	x, y           int32
	private        uint32
}

func run() error {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	if err := windows.CoInitializeEx(0, windows.COINIT_APARTMENTTHREADED); err != nil && err != syscall.Errno(1) {
		return err
	}
	defer windows.CoUninitialize()
	icc := [2]uint32{8, 1} // ICC_LISTVIEW_CLASSES
	ok, _, _ := windows.NewLazySystemDLL("comctl32.dll").NewProc("InitCommonControlsEx").Call(uintptr(unsafe.Pointer(&icc)))
	if ok == 0 {
		return errors.New("Windows list controls are unavailable.")
	}
	instance, _, _ = windows.NewLazySystemDLL("kernel32.dll").NewProc("GetModuleHandleW").Call(0)
	h, _, err := createDialog.Call(instance, 100, 0, windows.NewCallback(mainProc), 0)
	if h == 0 {
		return fmt.Errorf("Could not load Prokyon: %w", err)
	}
	defer func() {
		for _, font := range ui.fonts {
			if font != 0 {
				gdi.NewProc("DeleteObject").Call(font)
			}
		}
	}()
	if r, _, _ := user.NewProc("SetTimer").Call(h, 1, 1000, 0); r == 0 {
		return errors.New("The automatic lock timer could not start.")
	}
	if r, _, _ := wts.NewProc("WTSRegisterSessionNotification").Call(h, 0); r != 0 {
		defer wts.NewProc("WTSUnRegisterSessionNotification").Call(h)
	}
	visible(h, true)
	focus.Call(item(h, 22))
	get := user.NewProc("GetMessageW")
	route := user.NewProc("IsDialogMessageW")
	translate := user.NewProc("TranslateMessage")
	dispatch := user.NewProc("DispatchMessageW")
	keys := user.NewProc("GetKeyState")
	for {
		var m msg
		p := unsafe.Pointer(&m)
		n, _, e := get.Call(uintptr(p), 0, 0, 0)
		if int32(n) == -1 {
			return e
		}
		if n == 0 {
			return nil
		}
		if m.code == 0x100 || m.code == 0x104 || m.code == 0x201 || m.code == 0x204 || m.code == 0x20a {
			ui.touch()
		}
		if m.code == 0x100 {
			if ctrl, _, _ := keys.Call(0x11); ctrl&0x8000 != 0 && m.wparam == 'L' {
				ui.lock()
				continue
			}
			if m.wparam == 13 && m.hwnd == ui.list {
				ui.action(37)
				continue
			}
		}
		if used, _, _ := route.Call(h, uintptr(p)); used == 0 {
			translate.Call(uintptr(p))
			dispatch.Call(uintptr(p))
		}
		runtime.KeepAlive(&m)
	}
}

func main() {
	if err := run(); err != nil {
		message(0, err.Error(), windows.MB_ICONERROR)
	}
}
