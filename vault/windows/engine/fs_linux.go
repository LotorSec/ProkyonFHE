// Linux host implementation for interoperability tests and the reference CLI.
package engine

import (
	"os"
	"syscall"

	"golang.org/x/sys/unix"
)

func volumeRoot(root string) (*os.File, error) { return os.Open(root) }

func nativeOpen(parent *os.File, name string, kind openKind) (*os.File, error) {
	at := int(parent.Fd())
	flags := unix.O_NOFOLLOW | unix.O_CLOEXEC | unix.O_NONBLOCK | unix.O_NOCTTY
	switch kind {
	case createFile:
		flags |= unix.O_CREAT | unix.O_EXCL | unix.O_RDWR
	case createDir:
		if err := unix.Mkdirat(at, name, 0700); err != nil {
			return nil, err
		}
		fallthrough
	case readDir:
		flags |= unix.O_DIRECTORY
	default:
		var st unix.Stat_t
		if err := unix.Fstatat(at, name, &st, unix.AT_SYMLINK_NOFOLLOW); err != nil {
			return nil, err
		}
		mode := st.Mode & unix.S_IFMT
		if mode == unix.S_IFLNK {
			return nil, ErrReparse
		}
		if mode != unix.S_IFREG && (mode != unix.S_IFDIR || kind != readAny) {
			return nil, errItem
		}
	}
	fd, err := unix.Openat(at, name, flags, 0600)
	if err != nil {
		// O_DIRECTORY | O_NOFOLLOW reports ENOTDIR for a directory link.
		if kind == readDir && err == unix.ENOTDIR {
			var st unix.Stat_t
			if unix.Fstatat(at, name, &st, unix.AT_SYMLINK_NOFOLLOW) == nil && st.Mode&unix.S_IFMT == unix.S_IFLNK {
				return nil, ErrReparse
			}
		}
		return nil, err
	}
	return os.NewFile(uintptr(fd), name), nil
}

func checkInfo(_ *os.File, st os.FileInfo) error {
	if !st.IsDir() {
		links := st.Sys().(*syscall.Stat_t).Nlink
		if links == 0 {
			return errChanged
		}
		if links > 1 {
			return errItem
		}
	}
	return nil
}

func privateDir(dir *os.File) bool {
	st, err := dir.Stat()
	return err == nil && st.IsDir() && st.Mode()&0022 == 0 && st.Sys().(*syscall.Stat_t).Uid == uint32(os.Geteuid())
}

func sameChangeTime(a, b os.FileInfo) bool {
	return a.Sys().(*syscall.Stat_t).Ctim == b.Sys().(*syscall.Stat_t).Ctim
}

func lock(root, _ *os.File) error {
	return unix.Flock(int(root.Fd()), unix.LOCK_EX|unix.LOCK_NB)
}

func syncDir(dir *os.File) error { return dir.Sync() }

func sameStage(parent, file *os.File, name string) bool {
	var st unix.Stat_t
	if unix.Fstatat(int(parent.Fd()), name, &st, unix.AT_SYMLINK_NOFOLLOW) != nil {
		return false
	}
	var open unix.Stat_t
	return unix.Fstat(int(file.Fd()), &open) == nil && st.Dev == open.Dev && st.Ino == open.Ino
}

func renameExclusive(parent, file *os.File, temp, name string) error {
	if !sameStage(parent, file, temp) {
		return errChanged
	}
	at := int(parent.Fd())
	return unix.Renameat2(at, temp, at, name, unix.RENAME_NOREPLACE)
}

func discard(parent, file *os.File, temp string, kind openKind) {
	flags := 0
	if kind == createDir {
		// Keep nonempty metadata stages private. Never recursively delete.
		flags = unix.AT_REMOVEDIR
	}
	if sameStage(parent, file, temp) {
		unix.Unlinkat(int(parent.Fd()), temp, flags)
	}
}
