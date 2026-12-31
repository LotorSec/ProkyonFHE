package main

import (
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"io"
	"os"
)

func verify(r io.Reader, want string) error {
	h := sha256.New()
	if n, err := io.Copy(h, r); err != nil || n == 0 || hex.EncodeToString(h.Sum(nil)) != want {
		return errors.New("The installer payload failed its integrity check. Obtain a fresh copy from a trusted source.")
	}
	return nil
}

func vacant(path string) error {
	if _, err := os.Lstat(path); !os.IsNotExist(err) {
		return errors.New("Setup needs an unused location. Uninstall an earlier preview first, then check this path before retrying:\n\n" + path)
	}
	return nil
}
