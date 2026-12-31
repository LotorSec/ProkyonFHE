package desktop

import (
	"errors"
	"path/filepath"
	"strings"
	"testing"

	"golang.org/x/sys/windows"
)

func TestLongLocalPathAndHiddenAttribute(t *testing.T) {
	path := t.TempDir()
	for _, segment := range []string{strings.Repeat("a", 130), strings.Repeat("b", 130)} {
		path = filepath.Join(path, segment)
		if err := makeDirectory(path); err != nil {
			t.Fatal(err)
		}
	}
	f, err := pin(path)
	if err != nil {
		t.Fatal(err)
	}
	f.Close()
	if err := checkAttributes(path); err != nil {
		t.Fatal(err)
	}
	p, err := windows.UTF16PtrFromString(extendedPrefix + path)
	if err != nil {
		t.Fatal(err)
	}
	if err := windows.SetFileAttributes(p, windows.FILE_ATTRIBUTE_HIDDEN); err != nil {
		t.Fatal(err)
	}
	if err := checkAttributes(path); !errors.Is(err, errHidden) {
		t.Fatalf("hidden directory: %v", err)
	}
}

func TestWindowsPathLimit(t *testing.T) {
	if !validPathLength(strings.Repeat("🌟", 15000)) || validPathLength(strings.Repeat("🌟", 16500)) {
		t.Fatal("path length must be counted in UTF-16 code units")
	}
}
