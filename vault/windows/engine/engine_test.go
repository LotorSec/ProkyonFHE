package engine

import (
	"bytes"
	"crypto/rand"
	"encoding/json/v2"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

func must(t *testing.T, err error) {
	t.Helper()
	if err != nil {
		t.Fatal(err)
	}
}

func contents(t *testing.T, path string) []byte {
	t.Helper()
	data, err := os.ReadFile(path)
	must(t, err)
	return data
}

func expectEmpty(t *testing.T, dir string) {
	t.Helper()
	entries, err := os.ReadDir(dir)
	must(t, err)
	if len(entries) != 0 {
		t.Fatal("unexpected published or staged output")
	}
}

func TestRoundTrip(t *testing.T) {
	parent, source, out := t.TempDir(), t.TempDir(), t.TempDir()
	password := rand.Text() + "世界"
	if Create(parent, "short") == nil {
		t.Fatal("short passphrase")
	}
	expectEmpty(t, parent)
	must(t, Create(parent, password))
	if Create(parent, rand.Text()) == nil {
		t.Fatal("replaced existing vault")
	}
	if v, err := Open(parent, rand.Text()); err == nil {
		v.Close()
		t.Fatal("wrong passphrase accepted")
	}
	v, err := Open(parent, password)
	must(t, err)
	defer v.Close()
	if other, err := Open(parent, password); err == nil {
		other.Close()
		t.Fatal("second open")
	}
	parts := []string{"Documents", "旅行"}
	must(t, v.Mkdir(nil, parts[0]))
	must(t, v.Mkdir(parts[:1], parts[1]))
	if v.Mkdir(nil, parts[0]) == nil {
		t.Fatal("folder replaced")
	}
	root, err := v.List(nil)
	must(t, err)
	if !slices.Equal(root, []Entry{{Name: parts[0], Folder: true}}) {
		t.Fatal("root listing")
	}
	files := []Entry{}
	for i, size := range []int{0, 1, 4095, 4096, 4097, 8192, 2<<20 + 37} {
		name := "résumé" + string(rune('a'+i)) + ".bin"
		input := filepath.Join(source, name)
		data := make([]byte, size)
		rand.Read(data)
		must(t, os.WriteFile(input, data, 0600))
		must(t, v.Import(parts, input))
		files = append(files, Entry{Name: name, Size: int64(size)})
		if v.Import(parts, input) == nil {
			t.Fatal("import replaced existing file")
		}
	}
	listed, err := v.List(parts)
	must(t, err)
	if !slices.Equal(listed, files) {
		t.Fatal("nested listing or logical sizes")
	}
	v.Close()
	v.Close()
	if _, err := v.List(nil); err == nil {
		t.Fatal("closed session reused")
	}
	reopened, err := Open(parent, password)
	must(t, err)
	defer reopened.Close()
	for _, item := range files {
		dst := filepath.Join(out, "copy-"+item.Name)
		must(t, reopened.Export(parts, item.Name, dst))
		if !bytes.Equal(contents(t, dst), contents(t, filepath.Join(source, item.Name))) {
			t.Fatal("round trip")
		}
		must(t, os.WriteFile(dst, []byte("untouched"), 0600))
		if reopened.Export(parts, item.Name, dst) == nil || string(contents(t, dst)) != "untouched" {
			t.Fatal("export replaced existing file")
		}
	}
}

func TestValidation(t *testing.T) {
	for _, name := range []string{"", ".", "..", "x/y", "x\\y", "X:ads", "secret.identity", "private.pqkey", "test.prokyon-key",
		".Prokyon-VAULT", "Prokyon Recovery", "gocryptfs.conf", " name.", "file ", "bob\n", "abc\u202efoo",
		"con", "NUL.txt", "COM¹.log", "lpT9 .txt", "CONOUT$", "test?", "a*", strings.Repeat("x", 256)} {
		if ValidName(name) || ValidNewName(name) {
			t.Errorf("accepted reserved test case %q", name)
		}
	}
	for _, name := range []string{".hidden", strings.Repeat("é", 88)} {
		if !ValidName(name) || ValidNewName(name) {
			t.Fatalf("existing and new name rules for %q", name)
		}
	}
	if !ValidNewName(strings.Repeat("é", 87) + "a") {
		t.Fatal("valid 175-byte name rejected")
	}
	root := filepath.VolumeName(t.TempDir()) + string(os.PathSeparator)
	if err := Create(root, rand.Text()); err != ErrDriveRoot {
		t.Fatal("drive root", err)
	}
	for _, path := range []string{"relative", t.TempDir() + string(os.PathSeparator) + ".."} {
		if err := Create(path, rand.Text()); err == nil || strings.Contains(err.Error(), path) {
			t.Fatal("unsafe or leaked path")
		}
	}
	for _, size := range []int64{-1, 1, 17, 18, 19, 50, 4147, 4178} {
		aead, err := contentCipher(make([]byte, 32), false)
		must(t, err)
		f := format{content: aead}
		if _, err = f.plainSize(size); err == nil {
			t.Fatal("impossible ciphertext length", size)
		}
	}
	c := configFile{Version: version, FeatureFlags: []string{"HKDF", "DirIV", "EMENames", "GCMIV128", "Raw64", "LongNames"},
		EncryptedKey: make([]byte, 64), ScryptObject: scryptParams{Salt: make([]byte, 32), N: 1 << 30, R: 8, P: 1, KeyLen: 32}}
	c.EncryptedKey[0] = 1
	data, err := json.Marshal(c)
	must(t, err)
	if _, err = unlock(data, nil); err != errUnsupported {
		t.Fatal("scrypt cost")
	}
	c.ScryptObject.N = 1 << 17
	for _, flag := range []string{"HKDF", "FIDO2", "PlaintextNames", "XChaCha20Poly1305", "unknown"} {
		c.FeatureFlags = append(c.FeatureFlags[:6], flag)
		data, err = json.Marshal(c)
		must(t, err)
		if _, err = unlock(data, nil); err != errUnsupported {
			t.Fatal("invalid flag accepted")
		}
	}
}

func TestListWithSkipped(t *testing.T) {
	parent, source, out := t.TempDir(), t.TempDir(), t.TempDir()
	pw := rand.Text()
	must(t, Create(parent, pw))
	v, err := Open(parent, pw)
	must(t, err)
	defer v.Close()
	must(t, v.Mkdir(nil, "Reports"))
	input := filepath.Join(source, "data.bin")
	must(t, os.WriteFile(input, []byte("hello"), 0600))
	must(t, CheckImportSource(input))
	must(t, v.Import(nil, input))

	// Use the encrypted backing names so this test also runs on Windows.
	backing := filepath.Join(parent, folder)
	long := strings.Repeat("a", 200) + ":data"
	incompatible := []string{"name:part", "👩\u200d🔬", ".prokyon-import-123", "server.identity", long}
	for _, name := range incompatible {
		code, full := v.format.encode(name, v.iv)
		must(t, os.WriteFile(filepath.Join(backing, code), nil, 0600))
		if code != full {
			must(t, os.WriteFile(filepath.Join(backing, code+".name"), []byte(full), 0600))
		}
	}
	entries, skipped, err := v.ListWithSkipped(nil)
	must(t, err)
	want := []Entry{{Name: "Reports", Folder: true}, {Name: "data.bin", Size: 5}}
	if skipped != len(incompatible) || !slices.Equal(entries, want) {
		t.Fatalf("mixed folder returned %d entries and %d skips", len(entries), skipped)
	}
	if items, err := v.List(nil); err != ErrSkipped || items != nil {
		t.Fatal("strict listing returned an incomplete folder", err)
	}
	if _, err := v.List([]string{"Reports"}); err != nil {
		t.Fatal("unrelated child folder listing", err)
	}
	must(t, v.CheckNewItem(nil, "another"))
	for _, name := range []string{"DATA.bin", "reports", ".hidden", "server.identity"} {
		if err := v.CheckNewItem(nil, name); err == nil {
			t.Fatal("accepted collision or invalid name", name)
		}
	}
	dest := filepath.Join(out, "restored")
	if v.Export(nil, incompatible[0], dest) == nil {
		t.Fatal("unsupported direct export")
	}
	expectEmpty(t, out)
	must(t, v.Export(nil, "data.bin", dest))
	if !bytes.Equal(contents(t, input), contents(t, dest)) {
		t.Fatal("supported sibling export")
	}

	expectFailure := func(want error) {
		t.Helper()
		if items, skipped, err := v.ListWithSkipped(nil); items != nil || skipped != 0 || err != want {
			t.Fatalf("listing returned %d entries, %d skips and %v, want only %v", len(items), skipped, err, want)
		}
	}
	// A different, well-formed sidecar also decrypts to an unsupported name.
	// Its hash must be checked before deciding whether to skip the entry.
	code, full := v.format.encode(long, v.iv)
	sidecar := filepath.Join(backing, code+".name")
	_, wrong := v.format.encode(long+"2", v.iv)
	must(t, os.WriteFile(sidecar, []byte(wrong), 0600))
	expectFailure(errVerify)
	must(t, os.WriteFile(sidecar, []byte(full), 0600))
	badSize := filepath.Join(backing, code)
	must(t, os.WriteFile(badSize, []byte{1}, 0600))
	expectFailure(errVerify)
	must(t, os.WriteFile(badSize, nil, 0600))
	must(t, os.WriteFile(filepath.Join(backing, ivFile), make([]byte, 16), 0600))
	expectFailure(errChanged)
}

func TestRejectChangedData(t *testing.T) {
	parent, src, out := t.TempDir(), t.TempDir(), t.TempDir()
	pw := rand.Text()
	must(t, Create(parent, pw))
	v, err := Open(parent, pw)
	must(t, err)
	defer v.Close()
	name := "blocks.bin"
	data := make([]byte, 2*blockSize+7)
	rand.Read(data)
	input := filepath.Join(src, name)
	must(t, os.WriteFile(input, data, 0600))
	must(t, v.Import(nil, input))
	code, _ := v.format.encode(name, v.iv)
	backing := filepath.Join(parent, folder)
	path := filepath.Join(backing, code)
	original := contents(t, path)
	if bytes.Contains(original, data[:64]) {
		t.Fatal("plaintext at rest")
	}
	for _, offset := range []int{0, 2, headerSize, headerSize + 16, len(original) - 1} {
		damaged := bytes.Clone(original)
		damaged[offset] ^= 1
		must(t, os.WriteFile(path, damaged, 0600))
		if err = v.Export(nil, name, filepath.Join(out, name)); err == nil {
			t.Fatal("damaged export")
		}
		expectEmpty(t, out)
	}
	must(t, os.WriteFile(path, original, 0600))
	if v.Export(nil, name, filepath.Join(backing, "out")) == nil {
		t.Fatal("export to backing tree")
	}
	for _, bad := range []string{"..", "COM1", "etc/passwd", "file:stream", ".hidden", strings.Repeat("a", 176)} {
		if v.Mkdir(nil, bad) == nil {
			t.Fatal("unsafe folder name")
		}
	}
	if _, err = v.List([]string{".."}); err == nil {
		t.Fatal("unsafe navigation")
	}
	link := filepath.Join(src, "hardlink")
	if err = os.Link(input, link); err == nil {
		if CheckImportSource(link) == nil || v.Import(nil, link) == nil {
			t.Fatal("hard link accepted")
		}
	}
	must(t, os.WriteFile(filepath.Join(backing, ivFile), make([]byte, 16), 0600))
	if _, err = v.List(nil); err == nil {
		t.Fatal("changed IV")
	}
}

func TestExclusivePublication(t *testing.T) {
	path := t.TempDir()
	parent, err := localDir(path)
	must(t, err)
	defer parent.Close()
	err = publish(parent, "failed", createFile, func(f *os.File) error {
		if _, err := f.WriteString("partial"); err != nil {
			return err
		}
		return errVerify
	})
	if !errors.Is(err, errVerify) {
		t.Fatal("ignored verification failure")
	}
	expectEmpty(t, path)
	dest := filepath.Join(path, "target")
	err = publish(parent, "target", createFile, func(f *os.File) error {
		if _, err := f.WriteString("loser"); err != nil {
			return err
		}
		return os.WriteFile(dest, []byte("winner"), 0600)
	})
	if err == nil || string(contents(t, dest)) != "winner" {
		t.Fatal("concurrent destination replaced")
	}
	must(t, os.Remove(dest))
	expectEmpty(t, path)
}
