package main

import (
	"strings"
	"unsafe"

	"prokyon.local/windows/engine"
	"prokyon.local/windows/internal/desktop"
)

// Unicode list-view messages. The controls copy strings synchronously.
const (
	lvmDeleteAllItems   = 0x1009
	lvmGetNextItem      = 0x100c
	lvmSetExtendedStyle = 0x1036
	lvmInsertItemW      = 0x104d
	lvmInsertColumnW    = 0x1061
	lvmSetItemTextW     = 0x1074
)

type column struct {
	mask, format, width                                        uint32
	text                                                       *uint16
	max, sub, image, order, minWidth, defaultWidth, idealWidth int32
}

type row struct {
	mask, index, sub, state, stateMask uint32
	text                               *uint16
	max, image                         int32
	data                               uintptr
	indent, group, count               int32
	columns, formats                   uintptr
	groupIndex                         int32
}

func (w *workspace) initList() {
	w.list = item(w.h, 39)
	send.Call(w.list, lvmSetExtendedStyle, 0, 0x10000|0x20|0x4000) // Double buffer, full row, label tips
	var rect [4]int32
	user.NewProc("GetClientRect").Call(w.list, uintptr(unsafe.Pointer(&rect)))
	for i, title := range []string{"Name", "Type", "Size"} {
		col := column{mask: 7, text: wide(title), width: uint32(rect[2]) * []uint32{56, 22, 20}[i] / 100}
		if i == 2 {
			col.format = 1
		}
		send.Call(w.list, lvmInsertColumnW, uintptr(i), uintptr(unsafe.Pointer(&col)))
	}
}

func (w *workspace) populate(entries []engine.Entry) {
	send.Call(w.list, 0xb, 0, 0) // WM_SETREDRAW
	w.entries = nil
	send.Call(w.list, lvmDeleteAllItems, 0, 0)
	for i, e := range entries {
		kind, size := "File", desktop.Size(e.Size)
		if e.Folder {
			kind, size = "Folder", ""
		} else if strings.HasSuffix(strings.ToLower(e.Name), ".pqk") {
			kind = "Archive (.pqk)"
		}
		for j, value := range []string{e.Name, kind, size} {
			r := row{mask: 1, index: uint32(i), sub: uint32(j), text: wide(value)}
			if j == 0 {
				send.Call(w.list, lvmInsertItemW, 0, uintptr(unsafe.Pointer(&r)))
			} else {
				send.Call(w.list, lvmSetItemTextW, uintptr(i), uintptr(unsafe.Pointer(&r)))
			}
		}
	}
	w.entries = entries
	send.Call(w.list, 0xb, 1, 0)
	user.NewProc("InvalidateRect").Call(w.list, 0, 1)
	w.selection()
}

func (w *workspace) selected() (engine.Entry, bool) {
	i, _, _ := send.Call(w.list, lvmGetNextItem, ^uintptr(0), 2)
	if i >= uintptr(len(w.entries)) {
		return engine.Entry{}, false
	}
	return w.entries[i], true
}

func (w *workspace) selection() {
	e, ok := w.selected()
	enable(item(w.h, 37), ok && e.Folder && !w.busy)
	enable(item(w.h, 38), ok && !w.busy)
}
