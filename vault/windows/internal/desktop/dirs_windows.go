package desktop

import (
	"os"
	"path/filepath"
	"unicode/utf16"
	"unsafe"

	"golang.org/x/sys/windows"
	"prokyon.local/windows/engine"
)

func localVolume(path string) bool {
	vol := filepath.VolumeName(path)
	if len(vol) != 2 || !('A' <= vol[0] && vol[0] <= 'Z' || 'a' <= vol[0] && vol[0] <= 'z') || vol[1] != ':' {
		return false
	}
	root, err := windows.UTF16PtrFromString(vol + "\\")
	if err != nil {
		return false
	}
	kind := windows.GetDriveType(root)
	return kind == windows.DRIVE_FIXED || kind == windows.DRIVE_REMOVABLE
}

// Only prepend the extended-length prefix after checking a clean absolute
// drive-letter path. The Win32 calls otherwise depend on machine policy.
const extendedPrefix = `\\?\`

func validPathLength(path string) bool {
	// Include the terminator and room for metadata and staging names.
	n := len(extendedPrefix) + 1 + 64
	for _, r := range path {
		n += utf16.RuneLen(r)
	}
	return n <= 32767
}

func checkAttributes(path string) error {
	p, err := windows.UTF16PtrFromString(extendedPrefix + path)
	if err != nil {
		return errLocation
	}
	attr, err := windows.GetFileAttributes(p)
	if err != nil {
		return errLocation
	}
	if attr&windows.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
		return engine.ErrReparse
	}
	if attr&windows.FILE_ATTRIBUTE_HIDDEN != 0 {
		return errHidden
	}
	return nil
}

func openDirectory(path string) (*os.File, error) {
	p, err := windows.UTF16PtrFromString(extendedPrefix + path)
	if err != nil {
		return nil, errLocation
	}
	h, err := windows.CreateFile(p, windows.GENERIC_READ, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE,
		nil, windows.OPEN_EXISTING, windows.FILE_FLAG_OPEN_REPARSE_POINT|windows.FILE_FLAG_BACKUP_SEMANTICS, 0)
	if err != nil {
		return nil, errLocation
	}
	var info windows.ByHandleFileInformation
	if windows.GetFileInformationByHandle(h, &info) != nil || info.FileAttributes&windows.FILE_ATTRIBUTE_DIRECTORY == 0 {
		windows.CloseHandle(h)
		return nil, errLocation
	}
	if info.FileAttributes&windows.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
		windows.CloseHandle(h)
		return nil, engine.ErrReparse
	}
	buf := make([]uint16, 32768)
	n, err := windows.GetFinalPathNameByHandle(h, &buf[0], uint32(len(buf)), 0)
	if err != nil || n == 0 || n >= uint32(len(buf)) || filepath.Base(windows.UTF16ToString(buf[:n])) != filepath.Base(path) {
		windows.CloseHandle(h)
		return nil, errLocation
	}
	return os.NewFile(uintptr(h), path), nil
}

func makeDirectory(path string) error {
	p, err := windows.UTF16PtrFromString(extendedPrefix + path)
	if err != nil {
		return err
	}
	user, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return err
	}
	acl, err := windows.SecurityDescriptorFromString("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + user.User.Sid.String() + ")")
	if err != nil {
		return err
	}
	attr := windows.SecurityAttributes{SecurityDescriptor: acl}
	attr.Length = uint32(unsafe.Sizeof(attr))
	return windows.CreateDirectory(p, &attr)
}
