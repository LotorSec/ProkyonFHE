// Prokyon uses one Win32 UI thread and serializes all access to the engine.
// While a job runs, Lock hides names immediately and closes the session as
// soon as the job returns. The UI never closes a Vault under an active call.
package main

import (
	"errors"
	"fmt"
	"path/filepath"
	"strings"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
	"prokyon.local/windows/engine"
	"prokyon.local/windows/internal/desktop"
)

const jobDone = 0x8001

type result struct {
	v       *engine.Vault
	dir     []string
	entries []engine.Entry
	skipped int
	status  string
	err     error
}

type workspace struct {
	h, list                 uintptr
	fonts                   []uintptr
	v                       *engine.Vault
	dir                     []string
	entries                 []engine.Entry
	last                    time.Time
	busy, locking, quitting bool
	picker                  *fileDialog
	done                    chan result
	stop                    chan struct{}
}

var ui workspace

func (w *workspace) touch() {
	now := time.Now()
	if !w.locking && (w.v != nil || w.busy) && desktop.Expired(w.last, now) {
		w.hide()
		return
	}
	w.last = now
}

func (w *workspace) controls() {
	open := w.v != nil && !w.locking
	for id := uintptr(20); id <= 26; id++ {
		visible(item(w.h, id), !open)
	}
	for id := uintptr(30); id <= 40; id++ {
		visible(item(w.h, id), open)
	}
	if w.locking && w.stop != nil {
		// An idle timeout leaves the folder transfer running. An explicit
		// lock can still stop it between files.
		label(w.h, 30, "&Stop   Ctrl+L")
		visible(item(w.h, 30), true)
	} else {
		label(w.h, 30, "&Lock   Ctrl+L")
	}
	for _, id := range []uintptr{22, 23, 33, 34, 35, 36, 39} {
		enable(item(w.h, id), !w.busy)
	}
	enable(item(w.h, 31), !w.busy && len(w.dir) > 0)
	w.selection()
	switch {
	case w.locking:
		label(w.h, 11, "Lock requested")
		label(w.h, 20, "Finishing the current operation")
	case open:
		label(w.h, 11, "Unlocked    |    Locks after 15 minutes of inactivity")
		label(w.h, 32, strings.Join(append([]string{"Vault"}, w.dir...), "  /  "))
	default:
		label(w.h, 11, "Locked")
		label(w.h, 20, "Your vault is locked")
	}
}

func (w *workspace) lock() {
	if w.stop != nil {
		close(w.stop)
		w.stop = nil
	}
	w.hide()
}

// Idle expiry hides all names and closes the vault on completion. Only
// explicit lock, quit, suspend and session changes interrupt a folder copy.
func (w *workspace) hide() {
	if active.h != 0 {
		endDialog.Call(active.h, 0)
	}
	cancelPicker()
	w.entries = nil
	w.dir = nil
	send.Call(w.list, lvmDeleteAllItems, 0, 0)
	label(w.h, 32, "")
	w.locking = w.busy
	if w.busy {
		label(w.h, 50, "Lock pending. Wait for the operation to finish before leaving.")
	} else {
		if w.v != nil {
			w.v.Close()
			w.v = nil
		}
		label(w.h, 50, "Locked. Originals and exported copies remain outside the vault.")
	}
	w.controls()
	if !w.busy {
		if w.quitting {
			user.NewProc("DestroyWindow").Call(w.h)
		} else {
			focus.Call(item(w.h, 22))
		}
	}
}

func (w *workspace) start(status string, work func() result) {
	w.busy = true
	w.controls()
	label(w.h, 50, status)
	go func() {
		w.done <- work()
		post.Call(w.h, jobDone, 0, 0)
	}()
}

func browse(v *engine.Vault, dir []string, status string, err error) result {
	entries, skipped, listErr := v.ListWithSkipped(dir)
	if listErr != nil {
		v.Close()
		if err == nil {
			err = fmt.Errorf("The folder could not be read. The vault was locked. %w", listErr)
		}
		return result{err: err}
	}
	if status == "" || err != nil {
		switch len(entries) {
		case 0:
			status = "This folder is empty. Import a file or create a folder to get started."
			if skipped != 0 {
				status = "No supported items to show."
			}
		case 1:
			status = "1 item"
		default:
			status = fmt.Sprintf("%d items", len(entries))
		}
	}
	return result{v: v, dir: dir, entries: entries, skipped: skipped, status: status, err: err}
}

func (w *workspace) complete() {
	var r result
	select {
	case r = <-w.done:
	default:
		return
	}
	w.busy = false
	w.stop = nil
	w.v = r.v
	if w.locking || w.quitting || desktop.Expired(w.last, time.Now()) {
		w.lock()
		if !w.quitting && r.err != nil {
			message(w.h, "The operation failed before locking. Check both locations before retrying.", windows.MB_ICONWARNING)
		}
		return
	}
	if r.v == nil {
		w.lock()
	} else {
		w.dir = r.dir
		label(w.h, 40, desktop.ListNotice(r.skipped))
		w.populate(r.entries)
		w.controls()
		focus.Call(w.list)
	}
	if r.status != "" {
		label(w.h, 50, r.status)
	}
	if r.err != nil {
		var blocked *desktop.BlockedItem
		if errors.As(r.err, &blocked) {
			if r.v == nil {
				// The refresh failed and already locked the workspace.
				message(w.h, "The copy failed and the vault was locked. Check both locations.", windows.MB_ICONWARNING)
				return
			}
			label(w.h, 50, fmt.Sprintf("Copy blocked by %q", filepath.ToSlash(blocked.Item)))
			message(w.h, blocked.Cause.Error()+"\n\nSee the item in the status bar.", windows.MB_ICONWARNING)
			return
		}
		message(w.h, r.err.Error(), windows.MB_ICONWARNING)
	}
}

func (w *workspace) choose(title string, folder bool) string {
	path, err := pick(w.h, title, folder)
	w.touch()
	if err != nil {
		message(w.h, err.Error(), windows.MB_ICONWARNING)
		return ""
	}
	return path
}

func (w *workspace) confirmCopy(v *engine.Vault, question string) bool {
	confirmed := message(w.h, question, windows.MB_YESNO|windows.MB_DEFBUTTON2|windows.MB_ICONWARNING)
	w.touch()
	return confirmed && w.v == v
}

func (w *workspace) authenticate(create bool) {
	title := "Open vault - choose the folder containing .prokyon-vault"
	if create {
		title = "Create vault - choose a private parent folder"
	}
	parent := w.choose(title, true)
	if parent == "" {
		return
	}
	if strings.EqualFold(filepath.Base(parent), ".prokyon-vault") {
		message(w.h, "Choose the parent folder containing .prokyon-vault.", windows.MB_ICONINFORMATION)
		return
	}
	if create && !message(w.h, "Create .prokyon-vault here?\n\n"+parent+"\n\nExisting files in this folder stay readable. Import files into the vault to protect copies.", windows.MB_YESNO|windows.MB_ICONINFORMATION) {
		return
	}
	password := ask(w.h, parent, create)
	if password == "" {
		return
	}
	w.touch()
	w.start("Checking the vault. Please wait...", func() result {
		if create {
			if err := engine.Create(parent, password); err != nil {
				return result{err: err}
			}
		}
		v, err := engine.Open(parent, password)
		if err != nil {
			if create {
				err = fmt.Errorf("The vault was created. Open it again to continue. %w", err)
			}
			return result{err: err}
		}
		return browse(v, nil, "", nil)
	})
}

func (w *workspace) action(id uintptr) {
	if w.busy || w.locking || w.quitting {
		return
	}
	w.touch()
	v, dir := w.v, w.dir
	if v == nil {
		if id == 22 || id == 23 {
			w.authenticate(id == 23)
		}
		return
	}
	switch id {
	case 31, 33, 37:
		if id == 31 {
			if len(dir) == 0 {
				return
			}
			dir = dir[:len(dir)-1]
		}
		if id == 37 {
			entry, ok := w.selected()
			if !ok || !entry.Folder {
				return
			}
			dir = append(append([]string{}, dir...), entry.Name)
		}
		w.start("Reading the folder...", func() result { return browse(v, dir, "", nil) })
	case 34:
		name := ask(w.h, "", false)
		w.touch()
		if name != "" && w.v == v {
			w.start("Creating the folder...", func() result {
				err := v.CheckNewItem(dir, name)
				if err == nil {
					err = v.Mkdir(dir, name)
				}
				return browse(v, dir, "Folder created.", err)
			})
		}
	case 35, 36:
		title := "Import a file"
		if id == 36 {
			title = "Import a folder"
		}
		source := w.choose(title, id == 36)
		if source == "" || w.v != v {
			return
		}
		if !w.confirmCopy(v, "Import a copy using vault encryption only?\n\nThe original stays readable outside the vault. This does not add a separate .pqk lock.") {
			return
		}
		if id == 36 {
			stop := make(chan struct{})
			w.stop = stop
			w.start("Checking and importing the folder...", func() result {
				return browse(v, dir, "Folder imported. The originals remain outside the vault.", desktop.CopyFolder(v, dir, source, false, stop))
			})
			return
		}
		w.start("Importing a copy...", func() result {
			err := desktop.CheckImportSource(source)
			if err == nil {
				err = v.CheckNewItem(dir, filepath.Base(source))
			}
			if err == nil {
				err = v.Import(dir, source)
			}
			return browse(v, dir, "Imported. The original remains outside the vault.", err)
		})
	case 38:
		entry, ok := w.selected()
		if !ok {
			return
		}
		if !desktop.ValidName(entry.Name) || !filepath.IsLocal(entry.Name) {
			message(w.h, "This name cannot be exported to Windows.", windows.MB_ICONWARNING)
			return
		}
		dest := w.choose("Export - choose a private destination folder", true)
		if dest == "" || w.v != v {
			return
		}
		path := filepath.Join(dest, entry.Name)
		if !w.confirmCopy(v, "Export a copy outside the vault?\n\nOrdinary files will be readable even after locking. Inner .pqk archives stay encrypted. Existing files will not be replaced.") {
			return
		}
		if entry.Folder {
			stop := make(chan struct{})
			w.stop = stop
			w.start("Checking and exporting the folder...", func() result {
				return browse(v, dir, "Folder exported. Copies remain outside the vault.", desktop.CopyFolder(v, dir, path, true, stop))
			})
			return
		}
		w.start("Exporting a copy...", func() result {
			return browse(v, dir, "Exported. Locking the vault leaves this copy outside.", v.Export(dir, entry.Name, path))
		})
	}
}

type notification struct {
	from, id uintptr
	code     int32
}

func mainProc(h, msg, wp, lp uintptr) uintptr {
	w := &ui
	switch msg {
	case 0x110: // WM_INITDIALOG
		w.h = h
		w.done = make(chan result, 1)
		w.last = time.Now()
		w.fonts = []uintptr{heading(item(h, 10), 14), heading(item(h, 20), 14)}
		icon, _, _ := user.NewProc("LoadIconW").Call(instance, 1)
		send.Call(h, 0x80, 1, icon)
		send.Call(h, 0x80, 0, icon)
		w.initList()
		w.controls()
		label(h, 50, "Auto-lock is set to 15 minutes. Press Ctrl+L in the workspace to lock.")
		return 1
	case 0x111: // WM_COMMAND
		switch id := wp & 0xffff; id {
		case 30:
			w.lock()
		case 2:
			if w.v != nil {
				w.lock()
			}
		default:
			w.action(id)
		}
		return 1
	case 0x4e: // WM_NOTIFY
		// Only WM_NOTIFY carries a pointer to a native NMHDR. Other LPARAMs may be integers.
		n := *(**notification)(unsafe.Pointer(&lp))
		if n != nil && n.from == w.list {
			switch n.code {
			case -3:
				w.action(37) // NM_DBLCLK
			case -101:
				w.selection() // LVN_ITEMCHANGED
			}
		}
	case jobDone:
		w.complete()
		return 1
	case 0x113: // WM_TIMER
		if !w.locking && (w.v != nil || w.busy) && desktop.Expired(w.last, time.Now()) {
			w.hide()
		}
	case 0x2b1: // WM_WTSSESSION_CHANGE
		if wp == 7 || wp == 2 || wp == 4 {
			w.lock()
		} // Session lock or disconnect
	case 0x218: // WM_POWERBROADCAST
		if wp == 4 || wp == 18 {
			w.lock()
		} // Suspend or automatic resume
	case 0x10: // WM_CLOSE
		w.quitting = true
		w.lock()
		return 1
	case 2: // WM_DESTROY
		user.NewProc("PostQuitMessage").Call(0)
		return 1
	}
	return 0
}
