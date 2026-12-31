// Copyright (c) 2026 LotorSec. Licensed under the MIT license.
package main

import (
	"bytes"
	"crypto/sha256"
	"fmt"
	"io"
	"os"
	"os/exec"
	"strings"
	"testing"

	"filippo.io/age"
)

func shareCommand(t *testing.T, mode string, value string, files []*os.File, want int) []byte {
	t.Helper()
	cmd := exec.Command(os.Args[0], mode)
	cmd.Env = []string{"GOMAXPROCS=2"}
	cmd.ExtraFiles = files
	cmd.Stdin = strings.NewReader(value + "\n")
	var out, diag bytes.Buffer
	cmd.Stdout, cmd.Stderr = &out, &diag
	cmd.Run()
	if cmd.ProcessState == nil || cmd.ProcessState.ExitCode() != want || diag.Len() != 0 {
		t.Fatalf("%s status %v, wanted %d, diagnostic length %d", mode, cmd.ProcessState, want, diag.Len())
	}
	if want != 0 {
		if out.Len() != 0 {
			t.Fatal("failed operation returned a verification line")
		}
		return nil
	}
	in, result := fileBytes(t, files[0]), fileBytes(t, files[1])
	plain, cipher := in, result
	if mode == "receive" {
		plain, cipher = result, in
	}
	if out.String() != fmt.Sprintf("%x %x\n", sha256.Sum256(plain), sha256.Sum256(cipher)) {
		t.Fatal("incorrect verification line")
	}
	return result
}

func TestSharing(t *testing.T) {
	pub, private := temp(t, nil), temp(t, nil)
	wrapped := shareCommand(t, "identity", fixture, []*os.File{pub, private}, 0)
	public := bytes.TrimSuffix(fileBytes(t, pub), []byte("\n"))
	if !bytes.HasPrefix(public, []byte("age1pq1")) || bytes.Contains(wrapped, []byte("AGE-SECRET-KEY")) {
		t.Fatal("expected a hybrid recipient and encrypted identity")
	}
	// Recover independently through the upstream API.
	scrypt, err := age.NewScryptIdentity(fixture)
	if err != nil {
		t.Fatal(err)
	}
	r, err := age.Decrypt(bytes.NewReader(wrapped), scrypt)
	if err != nil {
		t.Fatal(err)
	}
	ids, err := age.ParseIdentities(r)
	if err != nil || len(ids) != 1 || ids[0].(*age.HybridIdentity).Recipient().String() != string(public) {
		t.Fatal("age did not recover the generated identity")
	}
	original := bytes.Repeat([]byte("synthetic protected bytes"), 13000)
	data := temp(t, original)
	sent := invoke(t, "share", original, string(public), 0)
	if bytes.Equal(sent, invoke(t, "share", original, string(public), 0)) {
		t.Fatal("deterministic share")
	}
	r, err = age.Decrypt(bytes.NewReader(sent), ids[0])
	if err != nil {
		t.Fatal(err)
	}
	recovered, err := io.ReadAll(r)
	if err != nil || !bytes.Equal(recovered, original) {
		t.Fatal("age roundtrip failed")
	}
	receive := func(payload []byte, password string, want int) []byte {
		return shareCommand(t, "receive", password, []*os.File{temp(t, payload), temp(t, nil), private}, want)
	}
	if !bytes.Equal(receive(sent, fixture, 0), original) {
		t.Fatal("wrong output")
	}
	receive(sent, fixture+"wrong", rejected)
	receive(sent[:len(sent)-1], fixture, rejected)
	other, err := age.GenerateHybridIdentity()
	if err != nil {
		t.Fatal(err)
	}
	receive(ageFile(t, original, other.Recipient()), fixture, rejected)
	shareCommand(t, "identity", fixture, []*os.File{data, temp(t, nil)}, failed)
	if !bytes.Equal(fileBytes(t, data), original) {
		t.Fatal("source modified")
	}
	shareCommand(t, "identity", "short", []*os.File{temp(t, nil), temp(t, nil)}, rejected)
}

func TestSingleRecipientOnly(t *testing.T) {
	legacy, err := age.GenerateX25519Identity()
	if err != nil {
		t.Fatal(err)
	}
	pub := legacy.Recipient().String()
	for _, value := range []string{"", "password", legacy.String(), pub + "\n" + pub, pub + " ", strings.Repeat("a", maxRecipient+1), "age1pq1test", "#comment\n" + pub} {
		invoke(t, "share", nil, value, rejected)
	}
	for _, plain := range [][]byte{nil, bytes.Repeat([]byte{'x'}, 65536)} {
		cipher := invoke(t, "share", plain, pub, 0)
		r, err := age.Decrypt(bytes.NewReader(cipher), legacy)
		if err != nil {
			t.Fatal(err)
		}
		result, err := io.ReadAll(r)
		if err != nil || !bytes.Equal(result, plain) {
			t.Fatal("classic age compatibility failed")
		}
	}
}
