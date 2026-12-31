// Copyright (c) 2026 LotorSec. Licensed under the MIT license.
//
// Linux-only, one operation per invocation. The parent owns both paths and
// must keep the staging file private until the helper has exited successfully.
package main

import (
	"bytes"
	"crypto/sha256"
	"errors"
	"fmt"
	"io"
	"math"
	"os"
	"runtime"
	"unicode/utf8"

	"filippo.io/age"
	"golang.org/x/sys/unix"
)

const (
	failed        = 1
	rejected      = 2
	maxWorkFactor = 18 // Pinned age's default encryption profile.
	maxPassword   = 255
)

// Read at most one byte beyond the longest valid frame. EOF after LF is
// required. Preserve bytes exactly, including leading and trailing spaces.
func passphrase(r io.Reader, seal bool) (string, int) {
	var line [maxPassword + 2]byte
	defer clear(line[:])
	n, err := io.ReadFull(r, line[:])
	if err != nil && err != io.EOF && err != io.ErrUnexpectedEOF {
		return "", failed
	}
	if n < 2 || n == len(line) || line[n-1] != '\n' {
		return "", rejected
	}
	p := line[:n-1]
	if !utf8.Valid(p) || bytes.ContainsAny(p, "\x00\r\n") || len(bytes.TrimSpace(p)) == 0 ||
		(seal && utf8.RuneCount(p) < 15) {
		return "", rejected
	}
	// The age API requires a Go string. Go and age may retain other copies.
	return string(p), 0
}

func inspect(f *os.File, output bool) (unix.Stat_t, bool) {
	var s unix.Stat_t
	if f == nil || unix.Fstat(int(f.Fd()), &s) != nil || s.Mode&unix.S_IFMT != unix.S_IFREG || s.Size < 0 {
		return s, false
	}
	flags, err := unix.FcntlInt(f.Fd(), unix.F_GETFL, 0)
	if err != nil || flags&unix.O_PATH != 0 || flags&unix.O_ACCMODE == unix.O_WRONLY {
		return s, false
	}
	if output && (s.Size != 0 || s.Nlink > 1 || int(s.Uid) != os.Geteuid() || s.Mode&07177 != 0 ||
		flags&unix.O_ACCMODE != unix.O_RDWR || flags&unix.O_APPEND != 0) {
		return s, false
	}
	_, err = f.Seek(0, io.SeekStart)
	return s, err == nil
}

func encrypt(src, stage *os.File, size int64, password string, buf []byte) bool {
	recipient, err := age.NewScryptRecipient(password)
	if err != nil {
		return false
	}
	w, err := age.Encrypt(stage, recipient)
	if err != nil {
		return false
	}
	// Hide File.WriteTo so CopyBuffer uses the buffer we clear.
	n, err := io.CopyBuffer(w, struct{ io.Reader }{src}, buf)
	if err != nil || n != size || w.Close() != nil || stage.Sync() != nil {
		return false
	}
	if _, err := src.Seek(0, io.SeekStart); err != nil {
		return false
	}
	_, err = stage.Seek(0, io.SeekStart)
	return err == nil
}

// Remember underlying read errors separately from age's format/authentication
// errors. Neither category's diagnostic strings may escape the process.
type ciphertextReader struct {
	r       io.Reader
	count   int64
	readErr bool
}

func (r *ciphertextReader) Read(p []byte) (int, error) {
	n, err := r.r.Read(p)
	r.count += int64(n)
	if err != nil && !errors.Is(err, io.EOF) {
		r.readErr = true
	}
	return n, err
}

// Both operations consume a complete passphrase-only age stream. On seal,
// verify every decrypted byte against the original and check both EOFs.
// On open, the parent may publish the private stage only after success.
func decrypt(plain, cipher *os.File, password string, verify bool, buf []byte) (string, int) {
	identity, err := age.NewScryptIdentity(password)
	if err != nil {
		return "", rejected
	}
	identity.SetMaxWorkFactor(maxWorkFactor)
	return decryptWithIdentity(plain, cipher, identity, verify, buf)
}

func decryptWithIdentity(plain, cipher *os.File, identity age.Identity, verify bool, buf []byte) (string, int) {
	plainHash, cipherHash := sha256.New(), sha256.New()
	source := &ciphertextReader{r: io.TeeReader(cipher, cipherHash)}
	invalid := func() (string, int) {
		if source.readErr || verify {
			return "", failed
		}
		return "", rejected
	}
	// A single native age header and nonce fit comfortably in 4 KiB. Limit
	// header processing only. The same reader continues into the payload.
	bounded := &io.LimitedReader{R: source, N: 4096}
	stream, err := age.Decrypt(bounded, identity)
	if err != nil {
		return invalid()
	}
	bounded.N = math.MaxInt64
	var check []byte
	if verify {
		check = make([]byte, len(buf))
		defer clear(check)
	}
	var total int64
	for {
		n, err := stream.Read(buf)
		if n > 0 {
			if verify {
				if _, e := io.ReadFull(plain, check[:n]); e != nil || !bytes.Equal(buf[:n], check[:n]) {
					return "", failed
				}
			} else if written, e := plain.Write(buf[:n]); e != nil || written != n {
				return "", failed
			}
			plainHash.Write(buf[:n])
			total += int64(n)
		}
		if err == io.EOF {
			break
		}
		if err != nil {
			return invalid()
		}
	}
	if verify {
		if n, err := plain.Read(buf[:1]); n != 0 || err != io.EOF {
			return "", failed
		}
	} else if plain.Sync() != nil {
		return "", failed
	}
	p, err := plain.Stat()
	if err != nil || p.Size() != total {
		return "", failed
	}
	c, err := cipher.Stat()
	if err != nil || c.Size() != source.count || source.readErr {
		return "", failed
	}
	return fmt.Sprintf("%x %x\n", plainHash.Sum(nil), cipherHash.Sum(nil)), 0
}

func run(args []string, stdin io.Reader, stdout io.Writer, src, stage *os.File) (status int) {
	defer func() {
		if recover() != nil {
			status = failed
		}
	}()
	if len(args) != 1 || (args[0] != "seal" && args[0] != "open") {
		return rejected
	}
	seal := args[0] == "seal"
	before, ok := inspect(src, false)
	out, ready := inspect(stage, true)
	if !ok || !ready || (before.Dev == out.Dev && before.Ino == out.Ino) {
		return failed
	}
	password, code := passphrase(stdin, seal)
	if code != 0 {
		return code
	}
	buf := make([]byte, 64*1024)
	defer clear(buf)
	plain, cipher := stage, src
	if seal {
		if !encrypt(src, stage, before.Size, password, buf) {
			return failed
		}
		// Release the first scrypt working set before the verification pass.
		runtime.GC()
		plain, cipher = src, stage
	}
	line, code := decrypt(plain, cipher, password, seal, buf)
	if code != 0 {
		return code
	}
	var after unix.Stat_t
	if unix.Fstat(int(src.Fd()), &after) != nil || before.Size != after.Size ||
		before.Mtim != after.Mtim || before.Ctim != after.Ctim {
		return failed
	}
	if n, err := io.WriteString(stdout, line); err != nil || n != len(line) {
		return failed
	}
	return 0
}

// Apply this in the helper after exec and before reading any secrets. The
// parent also limits core size, which alone does not cover piped crash dumps.
func disableDumps() error {
	if err := unix.Prctl(unix.PR_SET_DUMPABLE, 0, 0, 0, 0); err != nil {
		return err
	}
	value, err := unix.PrctlRetInt(unix.PR_GET_DUMPABLE, 0, 0, 0, 0)
	if err != nil || value != 0 {
		return errors.New("could not disable process dumps")
	}
	return nil
}

func main() {
	if disableDumps() != nil {
		os.Exit(failed)
	}
	src, stage := os.NewFile(3, "input"), os.NewFile(4, "stage")
	if len(os.Args) == 2 {
		switch os.Args[1] {
		case "identity", "share", "receive":
			var key *os.File
			if os.Args[1] == "receive" {
				key = os.NewFile(5, "private identity")
			}
			os.Exit(runShare(os.Args[1], os.Stdin, os.Stdout, src, stage, key))
		}
	}
	os.Exit(run(os.Args[1:], os.Stdin, os.Stdout, src, stage))
}
