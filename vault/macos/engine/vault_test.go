package main

import (
	"bytes"
	"crypto/rand"
	"encoding/json"
	"errors"
	"io"
	"log"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/rfjakob/gocryptfs/v2/internal/configfile"
	"github.com/rfjakob/gocryptfs/v2/internal/cryptocore"
	"github.com/rfjakob/gocryptfs/v2/internal/tlog"
	"golang.org/x/sys/unix"
)

func TestMain(m *testing.M) {
	tlog.Info.Enabled = false
	tlog.Warn.Logger.SetOutput(io.Discard)
	log.SetOutput(io.Discard)
	unix.Umask(0077)
	os.Exit(m.Run())
}

func TestVaultCipher(t *testing.T) {
	cf := configfile.ConfFile{
		Version:      2,
		EncryptedKey: make([]byte, 64),
		ScryptObject: configfile.ScryptKDF{Salt: make([]byte, 32), N: 131072, R: 8, P: 1, KeyLen: 32},
		FeatureFlags: []string{"HKDF", "DirIV", "Raw64", "EMENames", "LongNames", "GCMIV128"},
	}
	for _, n := range []int{65536, 131072} {
		cf.ScryptObject.N = n
		for flag, want := range map[string]cryptocore.AEADTypeEnum{
			"GCMIV128":          cryptocore.BackendGoGCM,
			"XChaCha20Poly1305": cryptocore.BackendXChaCha20Poly1305,
		} {
			cf.FeatureFlags[5] = flag
			if algo, err := vaultCipher(&cf); err != nil || algo != want {
				t.Fatal("unexpected content cipher", flag, n)
			}
		}
	}
	reject := func() {
		t.Helper()
		if _, err := vaultCipher(&cf); err != unsupported {
			t.Fatal("accepted an unsupported configuration")
		}
	}
	for _, flag := range []string{"AESSIV", "PlaintextNames", "HKDF", "Unknown", ""} {
		cf.FeatureFlags[5] = flag
		reject()
	}
	cf.FeatureFlags[5] = "XChaCha20Poly1305"
	cf.FeatureFlags = append(cf.FeatureFlags, "GCMIV128")
	reject()
	cf.FeatureFlags = cf.FeatureFlags[:6]
	cf.FeatureFlags[0] = "GCMIV128"
	reject()
	cf.FeatureFlags[0] = "HKDF"
	cf.ScryptObject.N = 262144
	reject()
}

func testParent(t *testing.T) (string, int) {
	t.Helper()
	path, err := filepath.EvalSymlinks(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	fd, err := localDir(path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { unix.Close(fd) })
	return path, fd
}

func TestPublish(t *testing.T) {
	path, fd := testParent(t)
	const dest = "file"
	save := func(f *os.File) error {
		if _, e := f.WriteString("fixture"); e != nil {
			return e
		}
		return f.Sync()
	}
	if err := publishFile(fd, dest, save); err != nil {
		t.Fatal(err)
	}
	if err := publishFile(fd, dest, save); !errors.Is(err, unix.EEXIST) {
		t.Fatal("replacement must fail", err)
	}
	err := publishFile(fd, "interrupted", func(f *os.File) error {
		if err := save(f); err != nil {
			return err
		}
		pending.cancel()
		return nil
	})
	if !errors.Is(err, changed) {
		t.Fatal("interrupted write published")
	}
	err = publishFile(fd, "failed", func(f *os.File) error {
		if err := save(f); err != nil {
			return err
		}
		return failed
	})
	if !errors.Is(err, failed) {
		t.Fatal("ignored verification failure")
	}
	entries, err := os.ReadDir(path)
	if err != nil || len(entries) != 1 || entries[0].Name() != dest {
		t.Fatal("unexpected published or staged file")
	}
	if st, err := statAt(fd, dest); err != nil || st.Mode&0777 != 0600 {
		t.Fatal("copy permissions")
	}
}

func TestLocations(t *testing.T) {
	path, fd := testParent(t)
	if err := os.Mkdir(filepath.Join(path, "regular"), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink("regular", filepath.Join(path, "alias")); err != nil {
		t.Fatal(err)
	}
	for _, p := range []string{path + "/alias", path + "/regular/..", path + "//regular", "relative"} {
		if f, err := localDir(p); err == nil {
			unix.Close(f)
			t.Fatal("unexpected directory accepted")
		}
	}
	if err := os.WriteFile(filepath.Join(path, ivFile), make([]byte, 16), 0400); err != nil {
		t.Fatal(err)
	}
	if _, err := readIV(fd); err == nil {
		t.Fatal("zero directory IV")
	}
	if localStillHere(path, fd) {
		t.Fatal("backing store used as export path")
	}
	for _, n := range []string{"", ".", "..", "foo/bar", " .\n", "x\x00y", folder, ".PROKYON-VAULT", "gocryptfs.conf", "test.pqkey", "private.identity", strings.Repeat("x", 256)} {
		if safeName(n) {
			t.Fatal("reserved or invalid name")
		}
	}
}

func TestProtocol(t *testing.T) {
	for _, input := range []string{"garbage", `{"op":"list"}`, `{"op":"init","password":"too short","parent":"/"}`, `{"op":"write","name":"lost.txt"}`} {
		var b bytes.Buffer
		serve(strings.NewReader(input+"\n"), &b)
		var response reply
		if err := json.Unmarshal(b.Bytes(), &response); err != nil || response.OK || response.Error == "" || strings.Contains(b.String(), "too short") {
			t.Fatal("invalid command handling")
		}
	}
}

func TestSessionIdentity(t *testing.T) {
	path, p := testParent(t)
	// Launch init as a separate invocation in smoke.py. This test uses an
	// absolute sandbox and restores the cwd before any other tests can run.
	cwd, err := os.Open(".")
	if err != nil {
		t.Fatal(err)
	}
	defer cwd.Close()
	pw := []byte(rand.Text())
	defer clear(pw)
	if err = initVault(p, path, pw); err != nil {
		cwd.Chdir()
		t.Fatal(err)
	}
	if err = cwd.Chdir(); err != nil {
		t.Fatal(err)
	}
	v, err := openVault(p, path, pw)
	if err != nil {
		t.Fatal(err)
	}
	defer v.close()
	if duplicate, e := openVault(p, path, pw); e == nil {
		duplicate.close()
		t.Fatal("second session")
	}
	var editor noteEditor
	if reply := v.run(&request{Op: "mkdir", Name: "Documents"}, &editor); !reply.OK {
		t.Fatal(reply.Error)
	}
	if e := os.Rename(filepath.Join(path, folder), filepath.Join(path, "moved")); e != nil {
		t.Fatal(e)
	}
	text := "data"
	if reply := v.run(&request{Op: "write", Name: "out.txt", Text: &text}, &editor); reply.OK || reply.Error != response(changed).Error {
		t.Fatal("detached vault write")
	}
}
