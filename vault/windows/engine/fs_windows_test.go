package engine

import (
	"os"
	"path/filepath"
	"testing"
)

func TestWindowsNamespace(t *testing.T) {
	for _, path := range []string{`\\server\share\folder`, `\\?\C:\folder`, `\\.\C:\folder`, `C:relative`, `C:\`} {
		if dir, err := localDir(path); err == nil {
			dir.Close()
			t.Fatal("unsupported namespace accepted")
		}
	}
	parent := t.TempDir()
	real := filepath.Join(parent, "real")
	link := filepath.Join(parent, "alias")
	must(t, os.Mkdir(real, 0700))
	if err := os.Symlink(real, link); err != nil {
		t.Skip("creating Windows symbolic links requires permission")
	}
	if dir, err := localDir(link); err == nil {
		dir.Close()
		t.Fatal("directory reparse point accepted")
	} else if err != ErrReparse {
		t.Fatal("directory reparse error", err)
	}
}

func TestWindowsStage(t *testing.T) {
	path := t.TempDir()
	dir, err := localDir(path)
	must(t, err)
	defer dir.Close()
	stage, err := openAt(dir, stagePrefix+"fixture", createFile)
	must(t, err)
	defer stage.Close()
	if other, err := os.Open(filepath.Join(path, stage.Name())); err == nil {
		other.Close()
		t.Fatal("another reader opened the unpublished staging file")
	}
	discard(dir, stage, stage.Name(), createFile)
	must(t, stage.Close())
	expectEmpty(t, path)
}
