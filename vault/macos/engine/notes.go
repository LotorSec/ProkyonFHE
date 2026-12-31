package main

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"io"
	"os"
	"path/filepath"
	"strings"
	"unicode/utf8"

	"golang.org/x/sys/unix"
)

const noteLimit = 1 << 20
const conflict publicError = "The original changed. Save a new copy or reopen the note."

func noteName(name string) bool {
	switch strings.ToLower(filepath.Ext(name)) {
	case ".txt", ".md", ".markdown":
		return true
	}
	return false
}

func validNote(name string, text *string) bool {
	return noteName(name) && text != nil && len(*text) <= noteLimit &&
		utf8.ValidString(*text) && !strings.ContainsRune(*text, 0)
}

// Only the latest read in this helper session can authorize a replacement.
// Keep metadata and a ciphertext digest, never the decrypted draft.
type noteEditor struct {
	token, code string
	dir, file   unix.Stat_t
	digest      [sha256.Size]byte
}

func fingerprint(f *os.File, size int64) ([sha256.Size]byte, error) {
	var sum [sha256.Size]byte
	h := sha256.New()
	n, err := io.Copy(h, io.NewSectionReader(f, 0, size+1))
	if err != nil || n != size {
		return sum, conflict
	}
	h.Sum(sum[:0])
	return sum, nil
}

func (e *noteEditor) run(v *vault, r *request, fd int, code string, check func() error) reply {
	if r.Op == "read" {
		*e = noteEditor{}
	} else if !validNote(r.Name, r.Text) || e.token == "" || r.Revision != e.token || code != e.code {
		return response(invalid)
	}
	var dir unix.Stat_t
	if !noteName(r.Name) || unix.Fstat(fd, &dir) != nil || !existsExact(fd, code) {
		return response(conflict)
	}
	src, before, err := regularAt(fd, code)
	if err != nil {
		return response(conflict)
	}
	defer src.Close()
	size, err := v.plainSize(before.Size)
	if err != nil || size > noteLimit {
		return response(publicError("Open a UTF-8 text or Markdown file up to 1 MiB."))
	}
	current := func() bool {
		now, err := statAt(fd, code)
		return err == nil && unchanged(now, before) && check() == nil
	}
	digest, err := fingerprint(src, before.Size)
	if err != nil {
		return response(err)
	}
	if r.Op == "read" {
		buf := make([]byte, size)
		defer clear(buf)
		err = readPlainStream(v.root, src, size, func(data []byte, off int64) error {
			copy(buf[off:], data)
			return nil
		})
		if err != nil || !current() {
			return response(publicError("Could not verify the note. Reopen the vault and try again."))
		}
		if !utf8.Valid(buf) || bytes.IndexByte(buf, 0) >= 0 {
			return response(publicError("Only UTF-8 text without NUL characters can be edited."))
		}
		*e = noteEditor{rand.Text(), code, dir, before, digest}
		text := string(buf)
		return reply{OK: true, Text: &text, Revision: e.token}
	}
	if !same(dir, e.dir) || !unchanged(before, e.file) || digest != e.digest {
		return response(conflict)
	}
	err = stageFile(fd, func(dst *os.File) error {
		return sealFile(v.root, dst, strings.NewReader(*r.Text), int64(len(*r.Text)))
	}, func(temp string, staged unix.Stat_t) error {
		if !existsExact(fd, code) || !current() {
			return conflict
		}
		// Exchange keeps both files until the displaced original is checked
		// and the new name is durable. Never fall back to truncate or unlink.
		if err := exchange(fd, temp, code); err != nil {
			return err
		}
		// Rename can change ctime on both inodes. Check identity, metadata
		// and the displaced ciphertext before removing the old version.
		matches := func(name string, expected unix.Stat_t) bool {
			st, err := statAt(fd, name)
			return err == nil && same(st, expected) && st.Nlink == 1 &&
				st.Size == expected.Size && st.Mtim == expected.Mtim
		}
		sum, readErr := fingerprint(src, before.Size)
		if readErr != nil || sum != digest || check() != nil || unix.Fsync(fd) != nil ||
			!matches(code, staged) || !matches(temp, before) {
			if matches(code, staged) && exchange(fd, temp, code) == nil && unix.Fsync(fd) == nil {
				return publicError("Could not confirm the save. The previous file was restored.")
			}
			// Preserve the staging entry if rollback was inconclusive.
			pending.name = ""
			return publicError("Save status uncertain. Check the vault before retrying.")
		}
		*e = noteEditor{}
		if unix.Unlinkat(fd, temp, 0) != nil || unix.Fsync(fd) != nil {
			return publicError("Note saved. Could not confirm cleanup of the previous encrypted version.")
		}
		return nil
	})
	return response(err)
}
