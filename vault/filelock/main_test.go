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

// The test executable doubles as the helper for real pipe, descriptor,
// status and output checks. All files and passphrases here are synthetic.
func TestMain(m *testing.M) {
	if len(os.Args) == 2 && os.Args[1] == "test-dump-policy" {
		if disableDumps() != nil {
			os.Exit(1)
		}
		os.Exit(0)
	}
	if len(os.Args) > 1 && (os.Args[1] == "seal" || os.Args[1] == "open" || os.Args[1] == "share" || os.Args[1] == "receive" || os.Args[1] == "identity") {
		main()
	}
	os.Exit(m.Run())
}

func TestDumpPolicyInChild(t *testing.T) {
	if err := exec.Command(os.Args[0], "test-dump-policy").Run(); err != nil {
		t.Fatal(err)
	}
}

const fixture = " synthetic ą sample phrase "

func temp(t *testing.T, data []byte) *os.File {
	t.Helper()
	f, err := os.CreateTemp(t.TempDir(), "fixture-")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { f.Close() })
	if _, err := f.Write(data); err != nil {
		t.Fatal(err)
	}
	return f // deliberately at EOF
}

func fileBytes(t *testing.T, f *os.File) []byte {
	t.Helper()
	data, err := os.ReadFile(f.Name())
	if err != nil {
		t.Fatal(err)
	}
	return data
}

func invoke(t *testing.T, mode string, data []byte, password string, want int) []byte {
	t.Helper()
	input, stage := temp(t, data), temp(t, nil)
	cmd := exec.Command(os.Args[0], mode)
	cmd.Env = []string{"GOMAXPROCS=2"}
	cmd.ExtraFiles = []*os.File{input, stage}
	cmd.Stdin = strings.NewReader(password + "\n")
	var out, diag bytes.Buffer
	cmd.Stdout, cmd.Stderr = &out, &diag
	err := cmd.Run()
	if cmd.ProcessState == nil || cmd.ProcessState.ExitCode() != want || diag.Len() != 0 {
		t.Fatalf("%s status %v, expected %d, diagnostic length %d", mode, err, want, diag.Len())
	}
	if !bytes.Equal(data, fileBytes(t, input)) {
		t.Fatal("input changed")
	}
	if want != 0 {
		if out.Len() != 0 {
			t.Fatal("failed operation produced output")
		}
		return nil // partial staging content is private and must be discarded
	}
	result := fileBytes(t, stage)
	plain, cipher := data, result
	if mode == "open" {
		plain, cipher = result, data
	}
	if out.String() != fmt.Sprintf("%x %x\n", sha256.Sum256(plain), sha256.Sum256(cipher)) {
		t.Fatal("incorrect verification line")
	}
	return result
}

func ageFile(t *testing.T, data []byte, recipient age.Recipient) []byte {
	t.Helper()
	stream, err := age.EncryptReader(bytes.NewReader(data), recipient)
	if err != nil {
		t.Fatal(err)
	}
	output, err := io.ReadAll(stream)
	if err != nil {
		t.Fatal(err)
	}
	return output
}

func TestSealOpensWithAge(t *testing.T) {
	original := bytes.Repeat([]byte{0, 1, 2, 3, 255}, 27001)
	cipher := invoke(t, "seal", original, fixture, 0)
	lines := bytes.SplitN(cipher, []byte("\n"), 3)
	if len(lines) != 3 || string(lines[0]) != "age-encryption.org/v1" ||
		!bytes.HasPrefix(lines[1], []byte("-> scrypt ")) || !bytes.HasSuffix(lines[1], []byte(" 18")) {
		t.Fatal("expected default binary age scrypt profile")
	}
	id, err := age.NewScryptIdentity(fixture)
	if err != nil {
		t.Fatal(err)
	}
	reader, err := age.Decrypt(bytes.NewReader(cipher), id)
	if err != nil {
		t.Fatal("age rejected the sealed file")
	}
	decoded, err := io.ReadAll(reader)
	if err != nil || !bytes.Equal(decoded, original) {
		t.Fatal("age round trip failed")
	}
	if !bytes.Equal(invoke(t, "open", cipher, fixture, 0), original) {
		t.Fatal("helper round trip failed")
	}
	if bytes.Equal(invoke(t, "seal", original, fixture, 0), cipher) {
		t.Fatal("expected fresh encryption")
	}
}

func TestEmptyAndExactChunk(t *testing.T) {
	encrypted := invoke(t, "seal", nil, fixture, 0)
	if len(invoke(t, "open", encrypted, fixture, 0)) != 0 {
		t.Fatal("empty file changed")
	}
	payload := bytes.Repeat([]byte("ab"), 32768)
	recipient, err := age.NewScryptRecipient("short")
	if err != nil {
		t.Fatal(err)
	}
	cipher := ageFile(t, payload, recipient)
	if !bytes.Equal(invoke(t, "open", cipher, "short", 0), payload) {
		t.Fatal("age import failed")
	}
}

func TestRejectedDocuments(t *testing.T) {
	recipient, err := age.NewScryptRecipient(fixture)
	if err != nil {
		t.Fatal(err)
	}
	payload := bytes.Repeat([]byte("fixture"), 19000)
	encrypted := ageFile(t, payload, recipient)
	invoke(t, "open", encrypted, "different fixture", rejected)
	invoke(t, "open", encrypted[:len(encrypted)-1], fixture, rejected)
	invoke(t, "open", append(bytes.Clone(encrypted), 0), fixture, rejected)
	damaged := bytes.Clone(encrypted)
	damaged[len(damaged)-1] ^= 1
	invoke(t, "open", damaged, fixture, rejected)
	invoke(t, "open", []byte("ordinary text"), fixture, rejected)
	id, err := age.GenerateHybridIdentity()
	if err != nil {
		t.Fatal(err)
	}
	invoke(t, "open", ageFile(t, nil, id.Recipient()), fixture, rejected)
}

func TestRejectsHigherWorkFactor(t *testing.T) {
	if testing.Short() {
		t.Skip("building a factor-19 age fixture takes 512 MiB")
	}
	recipient, err := age.NewScryptRecipient(fixture)
	if err != nil {
		t.Fatal(err)
	}
	recipient.SetWorkFactor(19)
	invoke(t, "open", ageFile(t, nil, recipient), fixture, rejected)
}

func TestVerificationComparesOriginal(t *testing.T) {
	recipient, err := age.NewScryptRecipient(fixture)
	if err != nil {
		t.Fatal(err)
	}
	cipher := ageFile(t, []byte("example"), recipient)
	for _, test := range []string{"changed", "example+"} {
		original, encrypted := temp(t, []byte(test)), temp(t, cipher)
		if _, err := original.Seek(0, io.SeekStart); err != nil {
			t.Fatal(err)
		}
		if _, err := encrypted.Seek(0, io.SeekStart); err != nil {
			t.Fatal(err)
		}
		if output, status := decrypt(original, encrypted, fixture, true, make([]byte, 1024)); status != failed || output != "" {
			t.Fatal("verification accepted a changed original")
		}
	}
}

func TestPasswordProtocol(t *testing.T) {
	for _, valid := range []string{strings.Repeat("x", 255), strings.Repeat("界", 15), fixture} {
		if got, status := passphrase(strings.NewReader(valid+"\n"), true); status != 0 || got != valid {
			t.Fatal("valid line was changed or refused")
		}
	}
	for _, bad := range []string{"", "\n", "     \n", fixture, fixture + "\nmore", fixture + "\n\n", fixture + "\r\n",
		fixture + "\x00\n", fixture + "\xff\n", strings.Repeat("x", 256) + "\n", strings.Repeat("界", 14) + "\n"} {
		if got, status := passphrase(strings.NewReader(bad), true); status != rejected || got != "" {
			t.Fatal("invalid line accepted")
		}
	}
}

func TestDescriptorAndArgumentContract(t *testing.T) {
	input, empty := temp(t, nil), temp(t, nil)
	occupied := temp(t, []byte("keep this synthetic content"))
	public := temp(t, nil)
	if err := public.Chmod(0644); err != nil {
		t.Fatal(err)
	}
	readonly, err := os.Open(empty.Name())
	if err != nil {
		t.Fatal(err)
	}
	defer readonly.Close()
	r, w, err := os.Pipe()
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	defer w.Close()
	for _, pair := range [][2]*os.File{{nil, empty}, {input, nil}, {input, input}, {r, empty}, {input, w},
		{input, public}, {input, occupied}, {input, readonly}} {
		var out bytes.Buffer
		if run([]string{"seal"}, strings.NewReader(fixture+"\n"), &out, pair[0], pair[1]) != failed || out.Len() != 0 {
			t.Fatal("invalid descriptor accepted")
		}
	}
	if string(fileBytes(t, occupied)) != "keep this synthetic content" {
		t.Fatal("nonempty stage overwritten")
	}
	for _, args := range [][]string{nil, {"seal", "extra"}, {"other"}} {
		var out bytes.Buffer
		if run(args, strings.NewReader(fixture+"\n"), &out, input, empty) != rejected || out.Len() != 0 {
			t.Fatal("invalid arguments accepted")
		}
	}
}
