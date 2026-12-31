package main

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/rfjakob/gocryptfs/v2/internal/configfile"
	"golang.org/x/sys/unix"
)

func TestPrivateNotes(t *testing.T) {
	t.Run("AES-256-GCM", func(t *testing.T) { exercisePrivateNotes(t, false) })
	t.Run("XChaCha20-Poly1305", func(t *testing.T) { exercisePrivateNotes(t, true) })
}

func exercisePrivateNotes(t *testing.T, xchacha bool) {
	parent, fd := testParent(t)
	// Initializing a vault normally happens in a one-shot process that
	// changes into the staging directory. Restore cwd on test cleanup.
	t.Chdir(parent)
	pass := "synthetic test passphrase"
	var err error
	if xchacha {
		// Create the optional Linux profile using upstream gocryptfs. This
		// lets the same test run on macOS without FUSE or a Linux executable.
		err = publishFolder(fd, folder, func(dir int) error {
			if e := unix.Fchdir(dir); e != nil {
				return e
			}
			return configfile.Create(&configfile.CreateArgs{
				Filename: config, Password: []byte(pass), LogN: 17, XChaCha20Poly1305: true,
			})
		})
	} else {
		_, err = start(&request{Op: "init", Parent: parent, Password: pass})
	}
	if err != nil {
		t.Fatal("init", err)
	}
	v, err := start(&request{Op: "open", Parent: parent, Password: pass})
	if err != nil {
		t.Fatal("open", err)
	}
	defer v.close()
	var editor noteEditor
	const name = "example.md"
	call := func(want bool, r request) reply {
		t.Helper()
		res := v.run(&r, &editor)
		if res.OK != want || (!want && (res.Text != nil || res.Revision != "")) {
			t.Fatalf("unexpected %s result, ok=%v", r.Op, res.OK)
		}
		return res
	}
	read := func(expected string) string {
		t.Helper()
		r := call(true, request{Op: "read", Name: name})
		if r.Text == nil || *r.Text != expected || r.Revision == "" {
			t.Fatal("note round trip")
		}
		return r.Revision
	}
	original, edit := "# first\n", "修正\r\n🦉"
	call(true, request{Op: "write", Name: name, Text: &original})
	token := read(original)
	code, err := v.names.EncryptAndHashName(name, v.iv)
	if err != nil {
		t.Fatal("name")
	}
	path := filepath.Join(parent, folder, code)
	cipher, err := os.ReadFile(path)
	if err != nil {
		t.Fatal("cipher fixture")
	}
	save := func(ok bool, token string, text *string) {
		t.Helper()
		call(ok, request{Op: "save", Name: name, Revision: token, Text: text})
	}
	for _, bad := range []string{"nul\x00text", "\xff", strings.Repeat("a", noteLimit+1)} {
		save(false, token, &bad)
	}
	save(false, token, nil)
	save(false, "wrong", &edit)
	call(false, request{Op: "save", Name: "other.txt", Revision: token, Text: &edit})
	if after, err := os.ReadFile(path); err != nil || !bytes.Equal(after, cipher) {
		t.Fatal("original changed")
	}
	// A concurrent replacement with even identical bytes invalidates an edit.
	other := filepath.Join(parent, "other")
	if os.WriteFile(other, cipher, 0600) != nil || os.Rename(other, path) != nil {
		t.Fatal("replace fixture")
	}
	save(false, token, &edit)
	token = read(original)
	// Inject a directory-validation failure after the atomic exchange.
	checks := 0
	res := editor.run(v, &request{Op: "save", Name: name, Revision: token, Text: &edit}, v.fd, code, func() error {
		checks++
		if checks == 2 {
			return changed
		}
		return nil
	})
	restored, err := os.ReadFile(path)
	if res.OK || checks != 2 || err != nil || !bytes.Equal(restored, cipher) {
		t.Fatal("post-exchange rollback")
	}
	token = read(original)
	save(true, token, &edit)
	save(false, token, &original)
	token = read(edit)
	empty := ""
	save(true, token, &empty)
	token = read(empty)
	save(true, token, &edit)
	token = read(edit)
	damaged, err := os.ReadFile(path)
	if err != nil || bytes.Contains(damaged, []byte(edit)) {
		t.Fatal("plaintext on disk")
	}
	damaged[len(damaged)-1] ^= 1
	if os.WriteFile(path, damaged, 0600) != nil {
		t.Fatal("damage fixture")
	}
	save(false, token, &original)
	call(false, request{Op: "read", Name: name})
	if after, err := os.ReadFile(path); err != nil || !bytes.Equal(damaged, after) {
		t.Fatal("damaged original changed")
	}
	for _, fixture := range []struct {
		name string
		data []byte
	}{
		{"binary.txt", []byte{0xff, 0xfe}}, {"nul.md", []byte{1, 0, 2}},
		{"large.md", bytes.Repeat([]byte{'x'}, noteLimit+1)}, {"plain.bin", []byte("text")},
	} {
		src := filepath.Join(parent, fixture.name)
		if os.WriteFile(src, fixture.data, 0600) != nil {
			t.Fatal("source")
		}
		r := request{Op: "import", Name: fixture.name, Path: src, Source: &sourceIdentity{}}
		call(false, r)
		r.Source = nil
		call(true, r)
		call(false, request{Op: "read", Name: fixture.name})
	}
	stages, err := filepath.Glob(filepath.Join(parent, folder, stagePrefix+"*"))
	if err != nil || len(stages) != 0 {
		t.Fatal("staging residue")
	}
}
