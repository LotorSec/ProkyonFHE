package main

import (
	"bytes"
	"crypto/sha256"
	"fmt"
	"os"
	"path/filepath"
	"testing"
)

func TestPayload(t *testing.T) {
	data := []byte("test fixture")
	want := fmt.Sprintf("%x", sha256.Sum256(data))
	if err := verify(bytes.NewReader(data), want); err != nil {
		t.Fatal(err)
	}
	for _, bad := range [][]byte{nil, data[:3], []byte("Test fixture"), append(data, '!')} {
		if err := verify(bytes.NewReader(bad), want); err == nil {
			t.Error("modified payload accepted")
		}
	}
}

func TestCollision(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "Prokyon.lnk")
	if err := vacant(path); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte("unrelated"), 0600); err != nil {
		t.Fatal(err)
	}
	if vacant(path) == nil || vacant(dir) == nil {
		t.Fatal("existing destination permitted")
	}
	if b, err := os.ReadFile(path); err != nil || string(b) != "unrelated" {
		t.Fatal("existing data changed")
	}
}
