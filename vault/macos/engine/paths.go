package main

import (
	"bytes"
	"github.com/rfjakob/gocryptfs/v2/internal/nametransform"
	"golang.org/x/sys/unix"
	"io"
	"os"
	"path/filepath"
	"strings"
	"unicode"
	"unicode/utf8"
)

const (
	folder      = ".prokyon-vault"
	config      = "gocryptfs.conf"
	ivFile      = "gocryptfs.diriv"
	dirFlags    = unix.O_RDONLY | unix.O_DIRECTORY | unix.O_CLOEXEC | unix.O_NOFOLLOW
	fileFlags   = unix.O_NONBLOCK | unix.O_CLOEXEC | unix.O_NOFOLLOW
	stagePrefix = ".prokyon-stage-"
)

func safeName(name string) bool {
	if !utf8.ValidString(name) || len(name) > 255 || strings.TrimSpace(name) == "" || name == "." || name == ".." ||
		strings.ContainsRune(name, '/') || strings.IndexFunc(name, unicode.IsControl) != -1 {
		return false
	}
	n := strings.ToLower(name)
	return n != folder && !strings.HasPrefix(n, "gocryptfs.") && !strings.HasPrefix(n, ".prokyon-") &&
		!strings.HasSuffix(n, ".identity") && !strings.HasSuffix(n, ".pqkey") && !strings.HasSuffix(n, ".prokyon-key")
}
func statAt(parent int, name string) (st unix.Stat_t, err error) {
	err = unix.Fstatat(parent, name, &st, unix.AT_SYMLINK_NOFOLLOW)
	return
}
func same(a, b unix.Stat_t) bool { return a.Dev == b.Dev && a.Ino == b.Ino }
func sameFD(a, b int) bool {
	var x, y unix.Stat_t
	return unix.Fstat(a, &x) == nil && unix.Fstat(b, &y) == nil && same(x, y)
}
func unchanged(a, b unix.Stat_t) bool {
	return same(a, b) && a.Size == b.Size && a.Mtim == b.Mtim && a.Ctim == b.Ctim && a.Nlink == b.Nlink
}
func ownedDir(fd int) bool {
	var st unix.Stat_t
	return unix.Fstat(fd, &st) == nil && st.Uid == uint32(os.Geteuid()) && st.Mode&0022 == 0 && st.Mode&unix.S_IFMT == unix.S_IFDIR
}

// Walk absolute paths without following links into a backing store.
func localDir(path string) (int, error) {
	if !filepath.IsAbs(path) || filepath.Clean(path) != path || path == "/" {
		return -1, invalid
	}
	fd, err := unix.Open("/", dirFlags, 0)
	if err != nil {
		return -1, err
	}
	for _, part := range strings.Split(path[1:], "/") {
		if !safeName(part) {
			unix.Close(fd)
			return -1, invalid
		}
		next, e := unix.Openat(fd, part, dirFlags, 0)
		unix.Close(fd)
		if e != nil {
			return -1, e
		}
		fd = next
		if _, e = statAt(fd, ivFile); e != unix.ENOENT {
			unix.Close(fd)
			return -1, invalid
		}
	}
	return fd, nil
}
func localStillHere(path string, fd int) bool {
	fresh, err := localDir(path)
	if err != nil {
		return false
	}
	defer unix.Close(fresh)
	return sameFD(fd, fresh)
}
func regularAt(parent int, name string) (*os.File, unix.Stat_t, error) {
	st, err := statAt(parent, name)
	if err != nil {
		return nil, st, err
	}
	if st.Mode&unix.S_IFMT != unix.S_IFREG || st.Nlink != 1 || st.Size < 0 {
		return nil, st, invalid
	}
	fd, err := unix.Openat(parent, name, fileFlags|unix.O_RDONLY, 0)
	if err != nil {
		return nil, st, err
	}
	var opened unix.Stat_t
	if unix.Fstat(fd, &opened) != nil || !unchanged(st, opened) {
		unix.Close(fd)
		return nil, st, changed
	}
	return os.NewFile(uintptr(fd), ""), st, nil
}
func metadata(parent int, name string, limit int64) ([]byte, unix.Stat_t, error) {
	f, st, err := regularAt(parent, name)
	if err != nil {
		return nil, st, err
	}
	defer f.Close()
	if st.Size <= 0 || st.Size > limit {
		return nil, st, unsupported
	}
	b, err := io.ReadAll(io.LimitReader(f, limit+1))
	after, e := statAt(parent, name)
	if err != nil || e != nil || !unchanged(st, after) || int64(len(b)) != st.Size {
		return nil, st, changed
	}
	return b, st, nil
}
func readIV(fd int) ([]byte, error) {
	b, _, err := metadata(fd, ivFile, nametransform.DirIVLen)
	if err != nil || len(b) != nametransform.DirIVLen || bytes.Equal(b, make([]byte, nametransform.DirIVLen)) {
		return nil, unsupported
	}
	return b, nil
}
func syncMetadata(fd int, name string) error {
	f, _, err := regularAt(fd, name)
	if err != nil {
		return err
	}
	defer f.Close()
	return f.Sync()
}
