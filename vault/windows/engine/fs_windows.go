package engine

import (
	"os"
	"path/filepath"
	"runtime"
	"unsafe"

	"golang.org/x/sys/windows"
)

func volumeRoot(root string) (*os.File, error) {
	// No UNC, NT device namespace, mapped network drives or volume-relative paths.
	if len(root) != 3 || root[1:] != ":\\" || !('A' <= root[0] && root[0] <= 'Z' || 'a' <= root[0] && root[0] <= 'z') {
		return nil, errInvalid
	}
	path, err := windows.UTF16PtrFromString(root)
	if err != nil {
		return nil, err
	}
	switch windows.GetDriveType(path) {
	case windows.DRIVE_FIXED, windows.DRIVE_REMOVABLE:
	default:
		return nil, errInvalid
	}
	h, err := windows.CreateFile(path, windows.FILE_GENERIC_READ, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE,
		nil, windows.OPEN_EXISTING, windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return nil, err
	}
	dir := os.NewFile(uintptr(h), root)
	st, err := dir.Stat()
	if err == nil {
		err = checkInfo(dir, st)
	}
	if err != nil {
		dir.Close()
		return nil, err
	}
	if !st.IsDir() {
		dir.Close()
		return nil, errInvalid
	}
	return dir, nil
}

func privateACL() (*windows.SECURITY_DESCRIPTOR, error) {
	user, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return nil, err
	}
	// Protected DACL on new objects. Existing directories are never modified.
	return windows.SecurityDescriptorFromString("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + user.User.Sid.String() + ")")
}

// NtCreateFile takes a directory handle. The sole remaining component
// is opened as a reparse point and rejected if it actually is one.
func nativeOpen(parent *os.File, name string, kind openKind) (*os.File, error) {
	defer runtime.KeepAlive(parent)
	objectName, err := windows.NewNTUnicodeString(name)
	if err != nil {
		return nil, err
	}
	attrs := windows.OBJECT_ATTRIBUTES{
		RootDirectory: windows.Handle(parent.Fd()), ObjectName: objectName,
		Attributes: windows.OBJ_CASE_INSENSITIVE,
	}
	attrs.Length = uint32(unsafe.Sizeof(attrs))
	access := uint32(windows.FILE_GENERIC_READ)
	share := uint32(windows.FILE_SHARE_READ)
	disposition := uint32(windows.FILE_OPEN)
	options := uint32(windows.FILE_SYNCHRONOUS_IO_NONALERT | windows.FILE_OPEN_REPARSE_POINT)
	switch kind {
	case readDir, createDir:
		options |= windows.FILE_DIRECTORY_FILE
		share |= windows.FILE_SHARE_WRITE
	case readFile, createFile:
		options |= windows.FILE_NON_DIRECTORY_FILE
	}
	if kind == createFile || kind == createDir {
		attrs.SecurityDescriptor, err = privateACL()
		if err != nil {
			return nil, err
		}
		access |= windows.FILE_GENERIC_WRITE | windows.DELETE
		disposition = windows.FILE_CREATE
		share = 0
	}
	var h windows.Handle
	err = windows.NtCreateFile(&h, access, &attrs, &windows.IO_STATUS_BLOCK{}, nil,
		windows.FILE_ATTRIBUTE_NORMAL, share, disposition, options, 0, 0)
	if err != nil {
		if status, ok := err.(windows.NTStatus); ok {
			return nil, status.Errno()
		}
		return nil, err
	}
	file := os.NewFile(uintptr(h), name)
	if disposition == windows.FILE_OPEN && !exactName(h, name) {
		defer file.Close()
		// A link can also prevent resolution of the final name.
		if err := checkHandle(h); err == ErrReparse {
			return nil, err
		}
		return nil, errInvalid
	}
	return file, nil
}

// NTFS normally folds case and accepts 8.3 aliases. The backing store's
// base64 names are case sensitive, and aliases must not bypass reserved names.
func exactName(h windows.Handle, name string) bool {
	buf := make([]uint16, 512)
	n, err := windows.GetFinalPathNameByHandle(h, &buf[0], uint32(len(buf)), 0)
	if err == nil && n >= uint32(len(buf)) && n <= 32768 {
		buf = make([]uint16, n+1)
		n, err = windows.GetFinalPathNameByHandle(h, &buf[0], uint32(len(buf)), 0)
	}
	return err == nil && n > 0 && n < uint32(len(buf)) && filepath.Base(windows.UTF16ToString(buf[:n])) == name
}

func checkInfo(f *os.File, _ os.FileInfo) error {
	defer runtime.KeepAlive(f)
	return checkHandle(windows.Handle(f.Fd()))
}

func checkHandle(h windows.Handle) error {
	var info windows.ByHandleFileInformation
	if err := windows.GetFileInformationByHandle(h, &info); err != nil {
		return err
	}
	if info.FileAttributes&windows.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
		return ErrReparse
	}
	if info.FileAttributes&windows.FILE_ATTRIBUTE_DIRECTORY == 0 {
		if info.NumberOfLinks == 0 {
			return errChanged
		}
		if info.NumberOfLinks > 1 {
			return errItem
		}
	}
	return nil
}

func privateDir(dir *os.File) bool {
	st, err := dir.Stat()
	return err == nil && st.IsDir() && checkInfo(dir, st) == nil
}

// Read handles deny write and delete sharing for their lifetime.
func sameChangeTime(a, b os.FileInfo) bool { return true }

// Lock one byte beyond the largest accepted config, leaving reads through
// fresh handles possible. Closing the pinned config releases the lock.
func lock(_, conf *os.File) error {
	defer runtime.KeepAlive(conf)
	return windows.LockFileEx(windows.Handle(conf.Fd()), windows.LOCKFILE_EXCLUSIVE_LOCK|windows.LOCKFILE_FAIL_IMMEDIATELY,
		0, 1, 0, &windows.Overlapped{Offset: maxConfig})
}

// Windows has no portable directory fsync. Files are flushed before rename.
func syncDir(*os.File) error { return nil }

func renameExclusive(parent, file *os.File, _ string, name string) error {
	defer runtime.KeepAlive(parent)
	defer runtime.KeepAlive(file)
	// FILE_RENAME_INFORMATION, relative to the pinned destination directory.
	// The zero ReplaceIfExists flag is essential, including after a race.
	var rename struct {
		ReplaceIfExists uint32
		RootDirectory   windows.Handle
		FileNameLength  uint32
		FileName        [256]uint16
	}
	path, err := windows.UTF16FromString(name)
	if err != nil || len(path) > len(rename.FileName) {
		return errInvalid
	}
	rename.RootDirectory = windows.Handle(parent.Fd())
	rename.FileNameLength = uint32(2 * (len(path) - 1))
	copy(rename.FileName[:], path)
	err = windows.NtSetInformationFile(windows.Handle(file.Fd()), &windows.IO_STATUS_BLOCK{},
		(*byte)(unsafe.Pointer(&rename)), uint32(unsafe.Sizeof(rename)), windows.FileRenameInformation)
	if status, ok := err.(windows.NTStatus); ok {
		return status.Errno()
	}
	return err
}

func discard(_, file *os.File, _ string, _ openKind) {
	defer runtime.KeepAlive(file)
	// Delete this object on close. Never resolve a replacement by name.
	remove := byte(1)
	windows.NtSetInformationFile(windows.Handle(file.Fd()), &windows.IO_STATUS_BLOCK{}, &remove, 1, windows.FileDispositionInformation)
}
