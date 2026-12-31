package engine

import (
	"bytes"
	"crypto/rand"
	"errors"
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
	stagePrefix = ".prokyon-stage-"
	maxConfig   = 65536
)

type openKind int

const (
	readFile openKind = iota
	readDir
	readAny
	createFile
	createDir
)

// One component only, including on the Linux interoperability build. Reject
// alternate data streams, device names and ambiguous Win32 normalization.
func component(name string) bool {
	if len(name) > 255 || !utf8.ValidString(name) || strings.TrimSpace(name) == "" ||
		strings.HasSuffix(name, ".") || strings.HasSuffix(name, " ") ||
		strings.ContainsAny(name, "\\/<>:\"|?*") || strings.IndexFunc(name, func(r rune) bool {
		return unicode.In(r, unicode.Cc, unicode.Cf, unicode.Zl, unicode.Zp)
	}) >= 0 {
		return false
	}
	base, _, _ := strings.Cut(name, ".")
	base = strings.ToUpper(strings.TrimRight(base, " "))
	switch base {
	case "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$":
		return false
	}
	if strings.HasPrefix(base, "COM") || strings.HasPrefix(base, "LPT") {
		suffix := base[3:]
		if utf8.RuneCountInString(suffix) == 1 && strings.Contains("0123456789¹²³", suffix) {
			return false
		}
	}
	return true
}

// ValidName checks one existing vault or local path component.
func ValidName(name string) bool {
	n := strings.ToLower(name)
	return component(name) && !strings.HasPrefix(n, ".prokyon-") && n != "prokyon recovery" &&
		!strings.HasPrefix(n, "gocryptfs.") && !strings.HasSuffix(n, ".pqkey") &&
		!strings.HasSuffix(n, ".identity") && !strings.HasSuffix(n, ".prokyon-key")
}

// ValidNewName checks one new import or folder name, including the UTF-8 byte limit.
func ValidNewName(name string) bool { return checkNewName(name) == nil }

func checkNewName(name string) error {
	if !ValidName(name) {
		return errInvalid
	}
	if len(name) > 175 || strings.HasPrefix(name, ".") {
		return errName
	}
	return nil
}

// All operations below the volume root use a pinned parent handle and one
// component. No OS operation resolves a path supplied by a decrypted name.
func openAt(parent *os.File, name string, kind openKind) (*os.File, error) {
	if !component(name) {
		return nil, errInvalid
	}
	file, err := nativeOpen(parent, name, kind)
	if err != nil {
		return nil, err
	}
	st, err := file.Stat()
	if err == nil {
		err = checkInfo(file, st)
	}
	if err != nil {
		file.Close()
		return nil, err
	}
	if (st.IsDir() && kind != readDir && kind != createDir && kind != readAny) ||
		(!st.IsDir() && (!st.Mode().IsRegular() || st.Size() < 0 || kind == readDir || kind == createDir)) {
		file.Close()
		return nil, errInvalid
	}
	return file, nil
}

func checkAbsent(parent *os.File, name string) error {
	file, err := openAt(parent, name, readAny)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	file.Close()
	return os.ErrExist
}

func localDir(path string) (*os.File, error) {
	if !filepath.IsAbs(path) || filepath.Clean(path) != path {
		return nil, errInvalid
	}
	root := filepath.VolumeName(path) + string(os.PathSeparator)
	if path == root {
		return nil, ErrDriveRoot
	}
	if len(path) < len(root) {
		return nil, errInvalid
	}
	dir, err := volumeRoot(root)
	if err != nil {
		return nil, err
	}
	for _, part := range strings.Split(path[len(root):], string(os.PathSeparator)) {
		if !ValidName(part) {
			dir.Close()
			return nil, errInvalid
		}
		child, e := openAt(dir, part, readDir)
		dir.Close()
		if e != nil {
			return nil, e
		}
		dir = child
		for _, marker := range []string{ivFile, config} {
			if err := checkAbsent(dir, marker); err != nil {
				dir.Close()
				if err == ErrReparse {
					return nil, err
				}
				return nil, errInvalid
			}
		}
	}
	return dir, nil
}

func sameFile(a, b *os.File) bool {
	x, e := a.Stat()
	y, f := b.Stat()
	return e == nil && f == nil && os.SameFile(x, y)
}

func sameLocal(path string, dir *os.File) bool {
	fresh, err := localDir(path)
	if err != nil {
		return false
	}
	defer fresh.Close()
	return sameFile(fresh, dir)
}

func stable(parent *os.File, name string, before os.FileInfo) bool {
	f, err := openAt(parent, name, readFile)
	if err != nil {
		return false
	}
	defer f.Close()
	after, err := f.Stat()
	return err == nil && os.SameFile(before, after) && before.Size() == after.Size() &&
		before.ModTime() == after.ModTime() && sameChangeTime(before, after)
}

func metadata(dir *os.File, name string, limit int64) ([]byte, error) {
	file, err := openAt(dir, name, readFile)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	before, err := file.Stat()
	if err != nil || before.Size() <= 0 || before.Size() > limit {
		return nil, errUnsupported
	}
	data, err := io.ReadAll(io.LimitReader(file, limit+1))
	if err != nil || int64(len(data)) != before.Size() || !stable(dir, name, before) {
		return nil, errChanged
	}
	return data, nil
}

func readIV(dir *os.File) ([]byte, error) {
	iv, err := metadata(dir, ivFile, 16)
	if err == ErrReparse {
		return nil, err
	}
	if err != nil || len(iv) != 16 || bytes.Equal(iv, make([]byte, 16)) {
		return nil, errUnsupported
	}
	return iv, nil
}

func putMetadata(dir *os.File, name string, data []byte) error {
	file, err := openAt(dir, name, createFile)
	if err != nil {
		return err
	}
	if _, err = file.Write(data); err == nil {
		err = file.Sync()
	}
	closeErr := file.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	got, err := metadata(dir, name, int64(len(data)))
	if err != nil || !bytes.Equal(got, data) {
		return errVerify
	}
	return nil
}

func publish(parent *os.File, name string, kind openKind, prepare func(*os.File) error) error {
	if !component(name) {
		return errInvalid
	}
	if err := checkAbsent(parent, name); err != nil {
		return err
	}
	temp := stagePrefix + rand.Text()
	file, err := openAt(parent, temp, kind)
	if err != nil {
		return err
	}
	defer file.Close()
	published := false
	defer func() {
		if !published {
			discard(parent, file, temp, kind)
		}
	}()
	if kind == createDir {
		iv := make([]byte, 16)
		rand.Read(iv)
		if err = putMetadata(file, ivFile, iv); err != nil {
			return err
		}
	}
	if err = prepare(file); err != nil {
		return err
	}
	if kind == createDir && syncDir(file) != nil {
		return errVerify
	}
	st, err := file.Stat()
	if err != nil || checkInfo(file, st) != nil {
		return errChanged
	}
	if err = renameExclusive(parent, file, temp, name); err != nil {
		return err
	}
	published = true
	if syncDir(parent) != nil {
		return errSync
	}
	return nil
}
