package main

import (
	"unsafe"

	"golang.org/x/sys/windows"
	"prokyon.local/windows/engine"
	"prokyon.local/windows/internal/desktop"
)

type prompt struct {
	h           uintptr
	path, value string
	create      bool
}

var active prompt
var promptCallback = windows.NewCallback(promptProc)

func ask(parent uintptr, path string, create bool) string {
	active = prompt{path: path, create: create}
	resource := uintptr(101)
	if path == "" {
		resource = 102
	}
	result, _, err := dialogBox.Call(instance, resource, parent, promptCallback, 0)
	value := active.value
	active = prompt{}
	if int32(result) == -1 {
		message(parent, err.Error(), windows.MB_ICONERROR)
	}
	return value
}

func promptProc(h, msg, wp, lp uintptr) uintptr {
	switch msg {
	case 0x110: // WM_INITDIALOG
		active.h = h
		send.Call(item(h, 61), 0xc5, 1024, 0) // EM_SETLIMITTEXT
		if active.path != "" {
			label(h, 60, active.path)
			send.Call(item(h, 63), 0xc5, 1024, 0)
			if active.create {
				setText.Call(h, uintptr(unsafe.Pointer(wide("Create a vault"))))
				label(h, 1, "Create vault")
			} else {
				for _, id := range []uintptr{62, 63} {
					visible(item(h, id), false)
				}
				label(h, 64, "Use the passphrase for the outer vault. Files with a separate lock will stay encrypted.")
			}
		}
		return 1
	case 0x111: // WM_COMMAND
		switch wp & 0xffff {
		case 1:
			value := input(item(h, 61))
			if active.path != "" {
				check := input(item(h, 63))
				if err := desktop.CheckPassword(value, check, active.create); err != nil {
					message(h, err.Error(), windows.MB_ICONWARNING)
					return 1
				}
				label(h, 61, "")
				label(h, 63, "")
			} else if !engine.ValidNewName(value) {
				message(h, "Choose a visible, Windows-compatible folder name of up to 175 UTF-8 bytes. Avoid reserved names and leading dots.", windows.MB_ICONWARNING)
				return 1
			}
			active.value = value
			endDialog.Call(h, 1)
			return 1
		case 2:
			endDialog.Call(h, 0)
			return 1
		}
	case 0x10: // WM_CLOSE
		endDialog.Call(h, 0)
		return 1
	}
	return 0
}
