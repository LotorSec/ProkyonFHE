package engine

import (
	"bytes"
	"crypto/rand"
	"encoding/json"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"testing"
)

func helper(t *testing.T, upstream bool) string {
	t.Helper()
	if testing.Short() {
		t.Skip("independent CLI builds")
	}
	mac, err := filepath.Abs("../../macos/engine")
	must(t, err)
	build := mac
	if upstream {
		// Reuse the exact upstream checksums, without introducing Unix-only
		// FUSE dependencies into the Windows module or editing the Mac helper.
		build = t.TempDir()
		for _, name := range []string{"go.mod", "go.sum"} {
			must(t, os.WriteFile(filepath.Join(build, name), contents(t, filepath.Join(mac, name)), 0600))
		}
		must(t, os.WriteFile(filepath.Join(build, "main.go"), contents(t, "testdata/upstream.go"), 0600))
	}
	out := filepath.Join(t.TempDir(), "oracle")
	cmd := exec.Command(filepath.Join(runtime.GOROOT(), "bin", "go"), "build", "-buildvcs=false", "-mod=readonly", "-tags", "without_openssl", "-o", out, ".")
	cmd.Dir = build
	cmd.Env = append(os.Environ(), "GOWORK=off", "CGO_ENABLED=0")
	if log, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build reference CLI: %v\n%s", err, log)
	}
	return out
}

func TestMacEngineInterop(t *testing.T) {
	cli := helper(t, false)
	parent := t.TempDir()
	password := rand.Text()
	session := func(init bool, steps ...map[string]any) {
		t.Helper()
		op := "open"
		if init {
			op = "init"
		}
		var input bytes.Buffer
		enc := json.NewEncoder(&input)
		must(t, enc.Encode(map[string]any{"op": op, "parent": parent, "password": password}))
		for _, step := range steps {
			must(t, enc.Encode(step))
		}
		cmd := exec.Command(cli)
		cmd.Dir = parent
		cmd.Stdin = &input
		output, err := cmd.Output()
		must(t, err)
		dec := json.NewDecoder(bytes.NewReader(output))
		for i := 0; i <= len(steps); i++ {
			var reply struct{ OK bool }
			if dec.Decode(&reply) != nil || !reply.OK {
				t.Fatalf("reference operation %d failed", i)
			}
		}
	}
	payload := make([]byte, 512*4096+123)
	rand.Read(payload)
	source := filepath.Join(parent, "from-mac.bin")
	must(t, os.WriteFile(source, payload, 0600))
	parts := []string{"旅行"}
	session(true)
	session(false, map[string]any{"op": "mkdir", "name": parts[0]},
		map[string]any{"op": "import", "name": "from-mac.bin", "path": source, "dir": parts})
	v, err := Open(parent, password)
	must(t, err)
	defer v.Close()
	items, err := v.List(parts)
	must(t, err)
	if !slices.Equal(items, []Entry{{Name: "from-mac.bin", Size: int64(len(payload))}}) {
		t.Fatal("reference listing")
	}
	dst := filepath.Join(parent, "windows-copy.bin")
	must(t, v.Export(parts, "from-mac.bin", dst))
	if !bytes.Equal(payload, contents(t, dst)) {
		t.Fatal("Mac to Windows bytes")
	}
	v.Close()

	// Start a separate vault for the reverse direction. This exercises
	// creation and unlocking on both sides in addition to content framing.
	parent = t.TempDir()
	must(t, Create(parent, password))
	v, err = Open(parent, password)
	must(t, err)
	defer v.Close()
	must(t, v.Mkdir(nil, parts[0]))
	must(t, v.Import(parts, dst))
	empty := filepath.Join(parent, "empty.bin")
	must(t, os.WriteFile(empty, nil, 0600))
	must(t, v.Import(parts, empty))
	v.Close()
	copyPath := filepath.Join(parent, "mac-copy.bin")
	emptyPath := filepath.Join(parent, "mac-empty.bin")
	session(false, map[string]any{"op": "list", "dir": parts},
		map[string]any{"op": "export", "name": "windows-copy.bin", "path": copyPath, "dir": parts},
		map[string]any{"op": "export", "name": "empty.bin", "path": emptyPath, "dir": parts})
	if !bytes.Equal(payload, contents(t, copyPath)) || len(contents(t, emptyPath)) != 0 {
		t.Fatal("Windows to Mac bytes")
	}
}

func TestUpstreamXChaChaInterop(t *testing.T) {
	cli := helper(t, true)
	parent, password := t.TempDir(), rand.Text()
	data := make([]byte, 3*4096+5)
	rand.Read(data)
	source := filepath.Join(parent, "fixture.bin")
	must(t, os.WriteFile(source, data, 0600))
	run := func(action string) {
		t.Helper()
		cmd := exec.Command(cli, action)
		cmd.Dir = parent
		cmd.Stdin = strings.NewReader(password)
		must(t, cmd.Run())
	}
	run("create")
	v, err := Open(parent, password)
	must(t, err)
	defer v.Close()
	name := strings.Repeat("a", 240) + ".bin"
	items, err := v.List(nil)
	must(t, err)
	if !slices.Equal(items, []Entry{{Name: name, Size: int64(len(data))}}) {
		t.Fatal("long-name listing")
	}
	dst := filepath.Join(parent, "copy.bin")
	must(t, v.Export(nil, name, dst))
	if !bytes.Equal(contents(t, dst), data) {
		t.Fatal("upstream XChaCha bytes")
	}
	must(t, v.Import(nil, source))
	v.Close()
	run("check")
}

func TestRejectLinksAndDetachedRoot(t *testing.T) {
	parent, local := t.TempDir(), t.TempDir()
	password := rand.Text()
	must(t, Create(parent, password))
	v, err := Open(parent, password)
	must(t, err)
	defer v.Close()

	source := filepath.Join(local, "data.bin")
	must(t, os.WriteFile(source, []byte("fixture"), 0600))
	link := filepath.Join(local, "alias.bin")
	must(t, os.Symlink(source, link))
	if CheckImportSource(link) != ErrReparse || v.Import(nil, link) != ErrReparse {
		t.Fatal("unexpected result for source link")
	}
	must(t, v.Import(nil, source))
	alias := filepath.Join(parent, "alias")
	must(t, os.Symlink(local, alias))
	if v.Export(nil, "data.bin", filepath.Join(alias, "out.bin")) != ErrReparse {
		t.Fatal("unexpected result for output directory link")
	}

	root := filepath.Join(parent, folder)
	code, _ := v.format.encode("alias.bin", v.iv)
	must(t, os.Symlink(source, filepath.Join(root, code)))
	hard, _ := v.format.encode("other.bin", v.iv)
	must(t, os.Link(source, filepath.Join(root, hard)))
	entries, skipped, err := v.ListWithSkipped(nil)
	must(t, err)
	if skipped != 2 || !slices.Equal(entries, []Entry{{Name: "data.bin", Size: 7}}) {
		t.Fatal("did not skip exactly the two linked items")
	}
	if v.CheckNewItem(nil, "ALIAS.bin") == nil {
		t.Fatal("accepted a collision with a skipped link")
	}
	if _, err = v.List(nil); err != ErrSkipped {
		t.Fatal("strict listing of ciphertext links", err)
	}
	if v.Export(nil, "alias.bin", filepath.Join(local, "out.bin")) == nil {
		t.Fatal("exported ciphertext link")
	}
	configPath := filepath.Join(root, config)
	original := contents(t, configPath)
	must(t, os.WriteFile(configPath, append(original, '\n'), 0600))
	if _, _, err = v.ListWithSkipped(nil); err != errChanged {
		t.Fatal("accepted changed configuration", err)
	}
	must(t, os.WriteFile(configPath, original, 0600))
	moved := filepath.Join(parent, "moved")
	must(t, os.Rename(root, moved))
	must(t, os.Symlink(moved, root))
	if _, _, err = v.ListWithSkipped(nil); err != errChanged {
		t.Fatal("accepted detached vault", err)
	}
	if v.Mkdir(nil, "detached") == nil {
		t.Fatal("write after directory moved")
	}
	if _, err = Open(parent, password); err != ErrReparse || Create(parent, password) != ErrReparse {
		t.Fatal("unexpected result for linked vault root", err)
	}
}
