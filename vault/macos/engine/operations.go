package main

import (
	"bytes"
	"github.com/rfjakob/gocryptfs/v2/internal/nametransform"
	"golang.org/x/sys/unix"
	"os"
	"path/filepath"
	"strings"
)

func (v *vault) list(fd int, iv []byte) ([]entry, error) {
	dup, err := unix.Openat(fd, ".", dirFlags, 0)
	if err != nil {
		return nil, err
	}
	f := os.NewFile(uintptr(dup), "")
	defer f.Close()
	codes, err := f.Readdirnames(20001)
	if err != nil {
		return nil, err
	}
	if len(codes) > 20000 {
		return nil, publicError("This folder is too large to display. Open it with Prokyon on Linux.")
	}
	items := make([]entry, 0, len(codes))
	for _, code := range codes {
		if code == ivFile || code == config || strings.HasPrefix(code, ".") || nametransform.NameType(code) == nametransform.LongNameFilename {
			continue
		}
		full := code
		if nametransform.IsLongContent(code) {
			raw, _, e := metadata(fd, code+nametransform.LongNameSuffix, 344)
			if e != nil {
				return nil, failed
			}
			full = string(raw)
		}
		name, e := v.names.DecryptName(full, iv)
		if e != nil || !safeName(name) {
			return nil, publicError("This vault contains an unsupported filename. Open it with Prokyon on Linux.")
		}
		roundTrip, e := v.names.EncryptAndHashName(name, iv)
		if e != nil || roundTrip != code {
			return nil, failed
		}
		st, e := statAt(fd, code)
		if e != nil {
			return nil, changed
		}
		item := entry{Name: name}
		switch st.Mode & unix.S_IFMT {
		case unix.S_IFDIR:
			item.Folder = true
		case unix.S_IFREG:
			if st.Nlink != 1 {
				return nil, unsupported
			}
			item.Size, e = v.plainSize(st.Size)
			if e != nil {
				return nil, e
			}
		default:
			return nil, publicError("Only regular files and folders are supported.")
		}
		items = append(items, item)
	}
	return items, nil
}

func (v *vault) run(r *request, editor *noteEditor) reply {
	fd, iv, err := v.walk(r.Dir)
	if err != nil {
		return response(err)
	}
	defer unix.Close(fd)
	check := func() error {
		fresh, nextIV, e := v.walk(r.Dir)
		if e != nil {
			return e
		}
		defer unix.Close(fresh)
		if !sameFD(fd, fresh) || !bytes.Equal(iv, nextIV) {
			return changed
		}
		return nil
	}
	if r.Op == "list" {
		items, e := v.list(fd, iv)
		if e != nil {
			return response(e)
		}
		if e := check(); e != nil {
			return response(e)
		}
		return reply{OK: true, Entries: &items}
	}
	if !safeName(r.Name) {
		return response(invalid)
	}
	code, err := v.names.EncryptAndHashName(r.Name, iv)
	if err != nil {
		return response(invalid)
	}
	if r.Op != "export" {
		if strings.HasPrefix(r.Name, ".") || nametransform.IsLongContent(code) {
			return response(publicError("Use a visible name of at most 175 UTF-8 bytes."))
		}
		if r.Op == "read" || r.Op == "save" {
			return editor.run(v, r, fd, code, check)
		}
		if _, e := statAt(fd, code); e != unix.ENOENT {
			return response(unix.EEXIST)
		}
	}
	switch r.Op {
	case "mkdir":
		if len(r.Dir) >= 64 {
			return response(invalid)
		}
		return response(publishFolder(fd, code, func(int) error { return check() }))
	case "write":
		if !validNote(r.Name, r.Text) {
			return response(invalid)
		}
		return response(publishFile(fd, code, func(dst *os.File) error {
			if err := sealFile(v.root, dst, strings.NewReader(*r.Text), int64(len(*r.Text))); err != nil {
				return err
			}
			return check()
		}))
	case "import", "export":
		return response(v.transfer(r, fd, code, check))
	default:
		return response(invalid)
	}
}

// Automatic imports must still refer to the directory and stable file
// selected by the watcher, even if a path was replaced before the request.
type sourceIdentity struct {
	FolderDevice, Device int64
	FolderInode, Inode   uint64
	Size, Seconds, Nanos int64
}

func (s *sourceIdentity) matches(local int, file unix.Stat_t) bool {
	var folder unix.Stat_t
	return unix.Fstat(local, &folder) == nil && int64(folder.Dev) == s.FolderDevice &&
		folder.Ino == s.FolderInode && int64(file.Dev) == s.Device && file.Ino == s.Inode &&
		file.Size == s.Size && file.Mtim.Sec == s.Seconds && file.Mtim.Nsec == s.Nanos
}

func (v *vault) transfer(r *request, fd int, code string, check func() error) error {
	dir, name := filepath.Dir(r.Path), filepath.Base(r.Path)
	if !safeName(name) || filepath.Clean(r.Path) != r.Path {
		return invalid
	}
	local, err := localDir(dir)
	if err != nil {
		return err
	}
	defer unix.Close(local)
	from, source, to, target := local, name, fd, code
	if r.Op == "export" {
		if !ownedDir(local) || !existsExact(fd, code) {
			return publicError("Choose a private destination folder and check the vault file.")
		}
		from, source, to, target = fd, code, local, name
	}
	if _, e := statAt(to, target); e != unix.ENOENT {
		return unix.EEXIST
	}
	src, before, err := regularAt(from, source)
	if err != nil {
		return err
	}
	defer src.Close()
	if r.Source != nil && (r.Op != "import" || name != r.Name || !r.Source.matches(local, before)) {
		return changed
	}
	return publishFile(to, target, func(dst *os.File) error {
		if r.Op == "import" {
			if err := sealFile(v.root, dst, src, before.Size); err != nil {
				return err
			}
		} else {
			size, e := v.plainSize(before.Size)
			if e != nil {
				return e
			}
			if err := openFile(v.root, src, dst, size); err != nil {
				return failed
			}
		}
		after, e := statAt(from, source)
		if e != nil || !unchanged(before, after) || !localStillHere(dir, local) {
			return changed
		}
		return check()
	})
}
