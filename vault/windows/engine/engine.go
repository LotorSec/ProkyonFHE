// Package engine reads and writes Prokyon gocryptfs vaults without a mount.
// A Vault serializes operations until Close releases its session lock.
package engine

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"unicode/utf8"
)

type publicError string

func (e publicError) Error() string { return string(e) }

const (
	// ErrDriveRoot means a selected location needs a folder below the drive root.
	ErrDriveRoot publicError = "Choose a folder inside the drive. Prokyon cannot use the drive root."
	// ErrReparse identifies a symbolic link, junction or other reparse point.
	ErrReparse publicError = "Choose a local path without symbolic links, junctions or cloud placeholders."
	// ErrSkipped means a strict listing would omit at least one entry.
	ErrSkipped publicError = "This folder contains items Windows cannot copy. Export supported items individually or open the vault on Linux."

	errInvalid     publicError = "Choose a supported name and an absolute, local path without links."
	errPassword    publicError = "Check the passphrase. New vaults require at least 15 characters and at most 255 UTF-8 bytes."
	errUnsupported publicError = "Unsupported or incomplete vault. Choose its parent folder."
	errUnlock      publicError = "Could not unlock. Check the passphrase and vault."
	errChanged     publicError = "The file or vault changed. Lock and reopen the vault."
	errBusy        publicError = "Vault busy or locking unavailable. Close other sessions first."
	errVerify      publicError = "File verification failed. No copy was published."
	errClosed      publicError = "The vault is locked."
	errSync        publicError = "Saved, but disk sync failed. Check the destination."
	errName        publicError = "Choose a visible name of at most 175 UTF-8 bytes."
	errItem        publicError = "Choose a regular file or folder without hard links."
	errCapacity    publicError = "This folder would exceed the vault listing limit. Choose a different folder."
	maxDepth                   = 64
	maxEntries                 = 20000
)

// OS errors often contain plaintext file names. Keep those inside the engine.
func public(err error) error {
	if err == nil {
		return nil
	}
	var safe publicError
	switch {
	case errors.As(err, &safe):
		return safe
	case errors.Is(err, os.ErrExist):
		return publicError("An item already exists. Choose a different name.")
	case errors.Is(err, os.ErrPermission):
		return publicError("Access denied. Check folder permissions.")
	default:
		return publicError("Could not complete the operation. Check the file, location and available space.")
	}
}

// Entry is a decrypted directory entry. Size is the logical length in bytes.
type Entry struct {
	Name   string
	Folder bool
	Size   int64
}

// Vault must not be copied. Call Close when the session ends.
type Vault struct {
	mu             sync.Mutex
	parent         string
	root, conf     *os.File
	configData, iv []byte
	format         *format
}

func validPassword(password string, creating bool) bool {
	return len(password) <= 255 && utf8.ValidString(password) && strings.TrimSpace(password) != "" &&
		!strings.ContainsAny(password, "\r\n\x00") && (!creating || utf8.RuneCountInString(password) >= 15)
}

// Create makes a new AES-256-GCM .prokyon-vault under an existing parent.
func Create(parent, password string) error {
	if !validPassword(password, true) {
		return errPassword
	}
	dir, err := localDir(parent)
	if err != nil {
		return public(err)
	}
	defer dir.Close()
	if !privateDir(dir) {
		return errInvalid
	}
	pw := []byte(password)
	defer clear(pw)
	return public(publish(dir, folder, createDir, func(stage *os.File) error {
		raw, err := newConfig(pw)
		if err != nil {
			return err
		}
		if err = putMetadata(stage, config, raw); err != nil {
			return err
		}
		got, err := metadata(stage, config, maxConfig)
		if err != nil {
			return err
		}
		if _, err = unlock(got, pw); err != nil {
			return err
		}
		if _, err = readIV(stage); err != nil {
			return err
		}
		if !sameLocal(parent, dir) {
			return errChanged
		}
		return nil
	}))
}

func openRoot(parent string) (*os.File, error) {
	dir, err := localDir(parent)
	if err != nil {
		return nil, err
	}
	defer dir.Close()
	if !privateDir(dir) {
		return nil, errInvalid
	}
	root, err := openAt(dir, folder, readDir)
	if err != nil {
		if err == ErrReparse {
			return nil, err
		}
		return nil, errUnsupported
	}
	if !privateDir(root) {
		root.Close()
		return nil, errInvalid
	}
	return root, nil
}

// Open authenticates the configuration and holds a session lock until Close.
func Open(parent, password string) (*Vault, error) {
	if !validPassword(password, false) {
		return nil, errPassword
	}
	root, err := openRoot(parent)
	if err != nil {
		return nil, public(err)
	}
	v := &Vault{parent: parent, root: root}
	ok := false
	defer func() {
		if !ok {
			v.Close()
		}
	}()
	v.conf, err = openAt(root, config, readFile)
	if err != nil {
		if err == ErrReparse {
			return nil, err
		}
		return nil, errUnsupported
	}
	if lock(root, v.conf) != nil {
		return nil, errBusy
	}
	v.iv, err = readIV(root)
	if err != nil {
		return nil, public(err)
	}
	v.configData, err = metadata(root, config, maxConfig)
	if err != nil {
		return nil, public(err)
	}
	pw := []byte(password)
	defer clear(pw)
	v.format, err = unlock(v.configData, pw)
	if err != nil {
		return nil, public(err)
	}
	check, _, err := v.walk(nil)
	if err != nil {
		return nil, public(err)
	}
	check.Close()
	ok = true
	return v, nil
}

// Close releases the session lock and drops the cipher references. Repeated
// calls are safe. Go does not expose a way to erase expanded cipher keys.
func (v *Vault) Close() {
	v.mu.Lock()
	defer v.mu.Unlock()
	v.format = nil
	if v.conf != nil {
		v.conf.Close()
		v.conf = nil
	}
	if v.root != nil {
		v.root.Close()
		v.root = nil
	}
	v.configData = nil
	v.iv = nil
	v.parent = ""
}

func (v *Vault) existing(dir *os.File, iv []byte, name string) (string, error) {
	if !ValidName(name) {
		return "", errInvalid
	}
	code, full := v.format.encode(name, iv)
	if full != code {
		if !v.format.longNames {
			return "", errUnsupported
		}
		sidecar, err := metadata(dir, code+".name", 344)
		if err != nil || string(sidecar) != full {
			return "", errVerify
		}
	}
	return code, nil
}

func (v *Vault) newName(iv []byte, name string) (string, error) {
	if err := checkNewName(name); err != nil {
		return "", err
	}
	code, _ := v.format.encode(name, iv)
	return code, nil
}

// Reopen through the selected path and compare pinned identities. Each
// invocation obtains a fresh directory cursor, including at the vault root.
func (v *Vault) walk(parts []string) (*os.File, []byte, error) {
	if v.format == nil {
		return nil, nil, errClosed
	}
	if len(parts) > maxDepth {
		return nil, nil, errInvalid
	}
	dir, err := openRoot(v.parent)
	if err != nil {
		return nil, nil, errChanged
	}
	ok := false
	defer func() {
		if !ok {
			dir.Close()
		}
	}()
	if !sameFile(v.root, dir) {
		return nil, nil, errChanged
	}
	conf, err := openAt(dir, config, readFile)
	if err != nil {
		return nil, nil, errChanged
	}
	defer conf.Close()
	if !sameFile(v.conf, conf) {
		return nil, nil, errChanged
	}
	data, err := metadata(dir, config, maxConfig)
	if err != nil || !bytes.Equal(v.configData, data) {
		return nil, nil, errChanged
	}
	iv, err := readIV(dir)
	if err != nil || !bytes.Equal(iv, v.iv) {
		return nil, nil, errChanged
	}
	for _, name := range parts {
		code, err := v.existing(dir, iv, name)
		if err != nil {
			return nil, nil, err
		}
		child, err := openAt(dir, code, readDir)
		if err != nil {
			return nil, nil, err
		}
		dir.Close()
		dir = child
		if !privateDir(dir) {
			return nil, nil, errInvalid
		}
		iv, err = readIV(dir)
		if err != nil {
			return nil, nil, err
		}
	}
	ok = true
	return dir, iv, nil
}

func (v *Vault) current(parts []string, dir *os.File, iv []byte) error {
	fresh, newIV, err := v.walk(parts)
	if err != nil {
		return err
	}
	defer fresh.Close()
	if !sameFile(fresh, dir) || !bytes.Equal(iv, newIV) {
		return errChanged
	}
	return nil
}

// List returns a complete listing or an error, including ErrSkipped when
// exporting the folder would omit unsupported entries.
func (v *Vault) List(parts []string) ([]Entry, error) {
	items, skipped, err := v.ListWithSkipped(parts)
	if err != nil {
		return nil, err
	}
	if skipped != 0 {
		return nil, ErrSkipped
	}
	return items, nil
}

// ListWithSkipped returns folders first and counts entries unsupported on
// Windows. The root is nil or an empty slice. A failed listing has no results.
func (v *Vault) ListWithSkipped(parts []string) ([]Entry, int, error) {
	v.mu.Lock()
	defer v.mu.Unlock()
	items, skipped, err := v.scan(parts, "")
	if err != nil {
		return nil, 0, public(err)
	}
	sort.Slice(items, func(i, j int) bool {
		if items[i].Folder != items[j].Folder {
			return items[i].Folder
		}
		return items[i].Name < items[j].Name
	})
	return items, skipped, nil
}

// CheckNewItem checks a proposed import or folder name for a case-insensitive
// collision and space in the listing. It does not reserve the name.
func (v *Vault) CheckNewItem(parts []string, name string) error {
	v.mu.Lock()
	defer v.mu.Unlock()
	if err := checkNewName(name); err != nil {
		return err
	}
	_, _, err := v.scan(parts, name)
	return public(err)
}

// scan runs under v.mu. A nonempty proposed name requests a collision and
// capacity check instead of collecting entries. Even skipped links occupy names.
func (v *Vault) scan(parts []string, proposed string) ([]Entry, int, error) {
	dir, iv, err := v.walk(parts)
	if err != nil {
		return nil, 0, err
	}
	defer dir.Close()
	before, err := dir.Stat()
	if err != nil {
		return nil, 0, errChanged
	}
	codes, err := dir.Readdirnames(maxEntries + 1)
	if err != nil {
		return nil, 0, err
	}
	if len(codes) > maxEntries {
		return nil, 0, publicError("This folder is too large to display.")
	}
	var items []Entry
	if proposed == "" {
		items = make([]Entry, 0, len(codes))
	}
	skipped, collision := 0, false
	for _, code := range codes {
		if code == config || code == ivFile || strings.HasPrefix(code, ".") ||
			(strings.HasPrefix(code, longPrefix) && strings.HasSuffix(code, ".name")) {
			continue
		}
		item, err := v.readEntry(dir, iv, code)
		if err != nil && err != ErrReparse && err != errItem {
			return nil, 0, err
		}
		if proposed != "" {
			collision = collision || strings.EqualFold(item.Name, proposed)
		} else if err != nil || !ValidName(item.Name) {
			skipped++
		} else {
			items = append(items, item)
		}
	}
	if err = v.current(parts, dir, iv); err != nil {
		return nil, 0, err
	}
	after, err := dir.Stat()
	if err != nil || before.ModTime() != after.ModTime() || !sameChangeTime(before, after) {
		return nil, 0, errChanged
	}
	if collision {
		return nil, 0, os.ErrExist
	}
	if proposed != "" && len(codes) == maxEntries {
		return nil, 0, errCapacity
	}
	return items, skipped, nil
}

func (v *Vault) readEntry(dir *os.File, iv []byte, code string) (Entry, error) {
	full := code
	if strings.HasPrefix(code, longPrefix) {
		if !component(code) {
			return Entry{}, errInvalid
		}
		sidecar, err := metadata(dir, code+".name", 344)
		if err != nil {
			return Entry{}, errVerify
		}
		full = string(sidecar)
	}
	name, err := v.format.decode(code, full, iv)
	if err != nil {
		return Entry{}, err
	}
	f, err := openAt(dir, code, readAny)
	if err != nil {
		return Entry{Name: name}, err
	}
	st, err := f.Stat()
	f.Close()
	if err != nil {
		return Entry{}, errChanged
	}
	item := Entry{Name: name, Folder: st.IsDir()}
	if !item.Folder {
		item.Size, err = v.format.plainSize(st.Size())
		if err != nil {
			return Entry{}, err
		}
	}
	return item, nil
}

// Mkdir publishes a directory containing a fresh directory IV.
func (v *Vault) Mkdir(parts []string, name string) error {
	v.mu.Lock()
	defer v.mu.Unlock()
	if len(parts) >= maxDepth {
		return errInvalid
	}
	dir, iv, err := v.walk(parts)
	if err != nil {
		return public(err)
	}
	defer dir.Close()
	code, err := v.newName(iv, name)
	if err != nil {
		return public(err)
	}
	return public(publish(dir, code, createDir, func(*os.File) error {
		return v.current(parts, dir, iv)
	}))
}

// Import copies a local regular file into the vault under its base name.
func (v *Vault) Import(dir []string, source string) error {
	return public(v.copyFile(dir, filepath.Base(source), source, false))
}

// CheckImportSource performs the same local path and regular-file checks as
// Import without writing anything. Import repeats them when it opens the file.
func CheckImportSource(path string) error {
	if err := checkNewName(filepath.Base(path)); err != nil {
		return err
	}
	dir, name, err := localFileParent(path)
	if err != nil {
		return public(err)
	}
	defer dir.Close()
	file, err := openAt(dir, name, readFile)
	if err != nil {
		return public(err)
	}
	return public(file.Close())
}

func localFileParent(path string) (*os.File, string, error) {
	leaf := filepath.Base(path)
	if !ValidName(leaf) || filepath.Clean(path) != path {
		return nil, "", errInvalid
	}
	dir, err := localDir(filepath.Dir(path))
	return dir, leaf, err
}

// Export writes a new plaintext file at the full destination path.
func (v *Vault) Export(dir []string, name, destination string) error {
	return public(v.copyFile(dir, name, destination, true))
}

func (v *Vault) copyFile(parts []string, name, path string, exporting bool) error {
	v.mu.Lock()
	defer v.mu.Unlock()
	dir, iv, err := v.walk(parts)
	if err != nil {
		return err
	}
	defer dir.Close()
	local, leaf, err := localFileParent(path)
	if err != nil {
		return err
	}
	defer local.Close()
	from, to := local, dir
	source, target := leaf, ""
	if exporting {
		if !privateDir(local) {
			return errInvalid
		}
		from, to = dir, local
		target = leaf
		source, err = v.existing(dir, iv, name)
	} else {
		target, err = v.newName(iv, name)
	}
	if err != nil {
		return err
	}
	src, err := openAt(from, source, readFile)
	if err != nil {
		return err
	}
	defer src.Close()
	st, err := src.Stat()
	if err != nil {
		return err
	}
	return publish(to, target, createFile, func(dst *os.File) error {
		if err := v.format.transfer(src, dst, st.Size(), exporting); err != nil {
			return err
		}
		if !stable(from, source, st) || !sameLocal(filepath.Dir(path), local) {
			return errChanged
		}
		return v.current(parts, dir, iv)
	})
}
