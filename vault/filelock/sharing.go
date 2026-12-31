// Copyright (c) 2026 LotorSec. Licensed under the MIT license.
package main

import (
	"bytes"
	"crypto/sha256"
	"fmt"
	"io"
	"os"
	"runtime"
	"strings"

	"filippo.io/age"
	"golang.org/x/sys/unix"
)

const maxRecipient = 2048
const maxIdentity = 4096

// Accept exactly one canonical native public key. In particular, never parse
// plugin configuration or recipient lists, and never fall back to a password.
func publicKey(r io.Reader) (age.Recipient, bool) {
	var line [maxRecipient + 2]byte
	defer clear(line[:])
	n, err := io.ReadFull(r, line[:])
	if err != io.ErrUnexpectedEOF || n < 2 || line[n-1] != '\n' {
		return nil, false
	}
	key := string(line[:n-1])
	if strings.HasPrefix(key, "age1pq1") {
		k, err := age.ParseHybridRecipient(key)
		return k, err == nil && k.String() == key
	}
	// Explicit compatibility with a classic recipient supplied by the owner.
	k, err := age.ParseX25519Recipient(key)
	return k, err == nil && k.String() == key
}

// Only the recipient has the private key. Compare hashes of the stream
// entering age and ciphertext leaving it against independent parent reads.
// This cannot prove the intended person controls the selected public key.
func share(src, stage *os.File, size int64, recipient age.Recipient) (string, int) {
	plain, cipher := sha256.New(), sha256.New()
	w, err := age.Encrypt(io.MultiWriter(stage, cipher), recipient)
	if err != nil {
		return "", rejected
	}
	buf := make([]byte, 64*1024)
	defer clear(buf)
	n, err := io.CopyBuffer(w, io.TeeReader(src, plain), buf)
	if err != nil || n != size || w.Close() != nil || stage.Sync() != nil {
		return "", failed
	}
	return fmt.Sprintf("%x %x\n", plain.Sum(nil), cipher.Sum(nil)), 0
}

// Keep the identity in the helper. Require an authenticated, passphrase-
// encrypted, bounded age file with one native identity. No system key search.
func readKey(f *os.File, password string) (age.Identity, bool) {
	info, err := f.Stat()
	if err != nil || info.Size() <= 0 || info.Size() > maxIdentity {
		return nil, false
	}
	scrypt, err := age.NewScryptIdentity(password)
	if err != nil {
		return nil, false
	}
	scrypt.SetMaxWorkFactor(maxWorkFactor)
	r, err := age.Decrypt(io.LimitReader(f, maxIdentity+1), scrypt)
	if err != nil {
		return nil, false
	}
	// ReadAll requires a clean authenticated EOF. A truncated underlying
	// stream must not be confused with a valid short identity.
	key, err := io.ReadAll(io.LimitReader(r, maxIdentity+1))
	defer clear(key)
	if err != nil || len(key) == 0 || len(key) > maxIdentity {
		return nil, false
	}
	ids, err := age.ParseIdentities(bytes.NewReader(key))
	if err != nil || len(ids) != 1 {
		return nil, false
	}
	switch ids[0].(type) {
	case *age.HybridIdentity, *age.X25519Identity:
		return ids[0], true
	}
	return nil, false
}

func createKey(public, secret *os.File, password string) (string, int) {
	id, err := age.GenerateHybridIdentity()
	if err != nil {
		return "", failed
	}
	recipient, err := age.NewScryptRecipient(password)
	if err != nil {
		return "", failed
	}
	cipher := sha256.New()
	w, err := age.Encrypt(io.MultiWriter(secret, cipher), recipient)
	if err != nil {
		return "", failed
	}
	key := append([]byte(id.String()), '\n')
	defer clear(key)
	if n, err := w.Write(key); err != nil || n != len(key) || w.Close() != nil || secret.Sync() != nil {
		return "", failed
	}
	if _, err = secret.Seek(0, io.SeekStart); err != nil {
		return "", failed
	}
	runtime.GC()
	check, ok := readKey(secret, password)
	verified, hybrid := check.(*age.HybridIdentity)
	if !ok || !hybrid || verified.Recipient().String() != id.Recipient().String() {
		return "", failed
	}
	line := id.Recipient().String() + "\n"
	if n, err := io.WriteString(public, line); err != nil || n != len(line) || public.Sync() != nil {
		return "", failed
	}
	return fmt.Sprintf("%x %x\n", sha256.Sum256([]byte(line)), cipher.Sum(nil)), 0
}

func sameObject(a, b unix.Stat_t) bool { return a.Dev == b.Dev && a.Ino == b.Ino }

func stable(f *os.File, before unix.Stat_t) bool {
	var after unix.Stat_t
	return unix.Fstat(int(f.Fd()), &after) == nil && sameObject(before, after) &&
		before.Size == after.Size && before.Mtim == after.Mtim && before.Ctim == after.Ctim
}

func runShare(action string, stdin io.Reader, stdout io.Writer, src, stage, key *os.File) (status int) {
	defer func() {
		if recover() != nil {
			status = failed
		}
	}()
	before, ok := inspect(src, action == "identity")
	out, ready := inspect(stage, true)
	if !ok || !ready || sameObject(before, out) {
		return failed
	}
	var line string
	switch action {
	case "share":
		recipient, ok := publicKey(stdin)
		if !ok {
			return rejected
		}
		line, status = share(src, stage, before.Size, recipient)
	case "identity", "receive":
		password, code := passphrase(stdin, action == "identity")
		if code != 0 {
			return code
		}
		if action == "identity" {
			line, status = createKey(src, stage, password)
		} else {
			info, ok := inspect(key, false)
			if !ok || sameObject(info, before) || sameObject(info, out) {
				return failed
			}
			id, ok := readKey(key, password)
			if !ok || !stable(key, info) {
				return rejected
			}
			buf := make([]byte, 64*1024)
			defer clear(buf)
			line, status = decryptWithIdentity(stage, src, id, false, buf)
		}
	default:
		return rejected
	}
	if status != 0 {
		return status
	}
	if action != "identity" && !stable(src, before) {
		return failed
	}
	if n, err := io.WriteString(stdout, line); err != nil || n != len(line) {
		return failed
	}
	return 0
}
