package desktop

import (
	"bytes"
	"crypto/rand"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"prokyon.local/windows/engine"
)

func TestFolderRoundTrip(t *testing.T) {
	must := func(err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
	}
	parent, source, out := t.TempDir(), t.TempDir(), t.TempDir()
	pwd := rand.Text()
	must(engine.Create(parent, pwd))
	v, err := engine.Open(parent, pwd)
	must(err)
	defer v.Close()

	src := filepath.Join(source, "Reports")
	must(os.MkdirAll(filepath.Join(src, "子", "Empty"), 0700))
	data := bytes.Repeat([]byte("test data"), 500)
	const name = "report.pqk"
	must(os.WriteFile(filepath.Join(src, "子", name), data, 0600))
	must(CopyFolder(v, nil, src, false, nil))
	if CopyFolder(v, nil, src, false, nil) == nil {
		t.Fatal("import merged existing folder")
	}
	dst := filepath.Join(out, "Reports")
	must(CopyFolder(v, nil, dst, true, nil))
	if CopyFolder(v, nil, dst, true, nil) == nil {
		t.Fatal("export merged existing folder")
	}
	for _, dir := range []string{src, dst} {
		b, err := os.ReadFile(filepath.Join(dir, "子", name))
		must(err)
		if !bytes.Equal(data, b) {
			t.Fatal("file changed")
		}
		st, err := os.Stat(filepath.Join(dir, "子", "Empty"))
		must(err)
		if !st.IsDir() {
			t.Fatal("empty directory missing")
		}
	}
	if CopyFolder(v, nil, filepath.Join(parent, ".prokyon-vault", "Reports"), true, nil) == nil {
		t.Fatal("export into vault")
	}
	cancel := make(chan struct{})
	close(cancel)
	if CopyFolder(v, nil, filepath.Join(t.TempDir(), "Reports"), true, cancel) == nil {
		t.Fatal("canceled folder transfer continued")
	}
	if err := os.Symlink(src, filepath.Join(source, "Link")); err == nil {
		if CopyFolder(v, nil, filepath.Join(source, "Link"), false, nil) == nil {
			t.Fatal("followed a link")
		}
	}
}

func testVault(t *testing.T) (*engine.Vault, string) {
	t.Helper()
	parent := t.TempDir()
	password := rand.Text()
	if err := engine.Create(parent, password); err != nil {
		t.Fatal(err)
	}
	v, err := engine.Open(parent, password)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(v.Close)
	return v, parent
}

func TestImportPreflightDoesNotPublish(t *testing.T) {
	v, _ := testVault(t)
	for _, tc := range []struct {
		name string
		item string
	}{
		{"hidden root", ".private"},
		{"hidden file", filepath.Join("Reports", "Nested", ".private")},
		{"reserved", filepath.Join("Reports", "Nested", "backup.pqkey")},
		{"utf8 bytes", filepath.Join("Reports", "Nested", strings.Repeat("星", 59))},
		{"hard link", filepath.Join("Reports", "Nested", "alias")},
		{"too deep", strings.Repeat("a"+string(filepath.Separator), maxLevels) + "deep"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			source := t.TempDir()
			item := filepath.Join(source, tc.item)
			if tc.name == "hidden root" || tc.name == "too deep" {
				if err := os.MkdirAll(item, 0700); err != nil {
					t.Fatal(err)
				}
			} else {
				if err := os.MkdirAll(filepath.Dir(item), 0700); err != nil {
					t.Fatal(err)
				}
				first := filepath.Join(source, "Reports", "A.txt")
				if err := os.WriteFile(first, []byte("synthetic"), 0600); err != nil {
					t.Fatal(err)
				}
				if tc.name == "hard link" {
					other := filepath.Join(source, "unrelated")
					if err := os.WriteFile(other, nil, 0600); err != nil {
						t.Fatal(err)
					}
					if err := os.Link(other, item); err != nil {
						t.Fatal(err)
					}
				} else if err := os.WriteFile(item, nil, 0600); err != nil {
					t.Fatal(err)
				}
			}
			name, _, _ := strings.Cut(tc.item, string(filepath.Separator))
			err := CopyFolder(v, nil, filepath.Join(source, name), false, nil)
			var blocked *BlockedItem
			if !errors.As(err, &blocked) || blocked.Item != tc.item {
				t.Fatalf("missing blocking item %q in %v", tc.item, err)
			}
			if items, err := v.List(nil); err != nil || len(items) != 0 {
				t.Fatalf("published before completing preflight: %v, %v", items, err)
			}
		})
	}
}

func TestImportPlanLimitAndChanges(t *testing.T) {
	root := filepath.Join(t.TempDir(), "Reports")
	if err := os.MkdirAll(filepath.Join(root, "Sub"), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "Sub", "data"), nil, 0600); err != nil {
		t.Fatal(err)
	}
	// Use a reduced item budget to exercise the boundary across directories.
	tr := transfer{left: 1}
	if _, err := tr.preflight(nil, root); !errors.Is(err, errLimit) {
		t.Fatalf("expected nested limit, got %v", err)
	}
	tr.left = 2
	plan, err := tr.preflight(nil, root)
	if err != nil || tr.left != 0 {
		t.Fatalf("exact limit: remaining=%d, err=%v", tr.left, err)
	}
	stop := make(chan struct{})
	tr.stop = stop
	close(stop)
	if err := tr.copy(nil, root, plan); !errors.Is(err, errStopped) {
		t.Fatalf("copied after cancellation: %v", err)
	}
	tr.stop = nil
	if err := os.Rename(filepath.Join(root, "Sub"), filepath.Join(root, "Renamed")); err != nil {
		t.Fatal(err)
	}
	if err := tr.copy(nil, root, plan); !errors.Is(err, errChanged) {
		t.Fatalf("copied changed source: %v", err)
	}
}

func TestExportPreflightDoesNotPublish(t *testing.T) {
	v, parent := testVault(t)
	root := filepath.Join(t.TempDir(), "Reports")
	if err := os.MkdirAll(filepath.Join(root, "Nested"), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "Nested", "sample"), []byte("synthetic"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := CopyFolder(v, nil, root, false, nil); err != nil {
		t.Fatal(err)
	}
	// An extra hard link makes the only nested file incompatible.
	err := filepath.WalkDir(filepath.Join(parent, ".prokyon-vault"), func(path string, d os.DirEntry, err error) error {
		if err != nil || d.IsDir() || strings.HasPrefix(d.Name(), "gocryptfs.") {
			return err
		}
		return os.Link(path, filepath.Join(parent, "alias"))
	})
	if err != nil {
		t.Fatal(err)
	}
	items, skipped, err := v.ListWithSkipped([]string{"Reports", "Nested"})
	if err != nil || skipped != 1 || len(items) != 0 {
		t.Fatalf("browse: items=%v skipped=%d err=%v", items, skipped, err)
	}
	dst := filepath.Join(t.TempDir(), "Reports")
	if err := CopyFolder(v, nil, dst, true, nil); !errors.Is(err, engine.ErrSkipped) {
		t.Fatalf("strict copy expected, got %v", err)
	}
	if _, err := os.Lstat(dst); !os.IsNotExist(err) {
		t.Fatalf("published incomplete folder: %v", err)
	}
	if err := os.Remove(filepath.Join(parent, "alias")); err != nil {
		t.Fatal(err)
	}
	// Simulate an existing case-sensitive vault from another platform.
	if err := v.Mkdir([]string{"Reports", "Nested"}, "SAMPLE"); err != nil {
		t.Fatal(err)
	}
	if err := CopyFolder(v, nil, dst, true, nil); !errors.Is(err, errCollision) {
		t.Fatalf("case collision: %v", err)
	}
	if _, err := os.Lstat(dst); !os.IsNotExist(err) {
		t.Fatalf("published before checking for name conflicts: %v", err)
	}
}

func TestFailureAfterPreflightKeepsPartialWarning(t *testing.T) {
	v, _ := testVault(t)
	root := filepath.Join(t.TempDir(), "Reports")
	file := filepath.Join(root, "Nested", "example.txt")
	if err := os.MkdirAll(filepath.Dir(file), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(file, []byte("fixture"), 0600); err != nil {
		t.Fatal(err)
	}
	tr := transfer{v: v, left: maxItems - 1}
	plan, err := tr.preflight(nil, root)
	if err != nil {
		t.Fatal(err)
	}
	// Keep the directory listing identical, but make the file ineligible.
	if err := os.Link(file, filepath.Join(filepath.Dir(root), "extra")); err != nil {
		t.Fatal(err)
	}
	err = tr.copy(nil, root, plan)
	if err == nil {
		t.Fatal("copy should refuse the newly linked file")
	}
	var blocked *BlockedItem
	if !errors.As(copyFailure(err), &blocked) || blocked.Item != filepath.Join("Reports", "Nested", "example.txt") {
		t.Fatalf("expected a specific item, got %v", err)
	}
	if msg := blocked.Cause.Error(); !strings.Contains(msg, "partial") || strings.Contains(msg, "example.txt") {
		t.Fatalf("expected a name-free warning, got %v", msg)
	}
}
