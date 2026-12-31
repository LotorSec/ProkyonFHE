// This Linux-only oracle is compiled under a temporary copy of the macOS
// helper's pinned module. It imports no code from the Windows engine.
package main

import (
	"bytes"
	"io"
	"log"
	"os"
	"path/filepath"
	"strings"

	"github.com/rfjakob/gocryptfs/v2/internal/configfile"
	"github.com/rfjakob/gocryptfs/v2/internal/contentenc"
	"github.com/rfjakob/gocryptfs/v2/internal/cryptocore"
	"github.com/rfjakob/gocryptfs/v2/internal/nametransform"
	"github.com/rfjakob/gocryptfs/v2/internal/tlog"
)

func check(ok bool) {
	if !ok {
		os.Exit(1)
	}
}

func main() {
	tlog.Info.Enabled = false
	tlog.Warn.Enabled = false
	tlog.Warn.Logger.SetOutput(io.Discard)
	log.SetOutput(io.Discard)
	// The caller uses a disposable working directory and private pipe.
	password, err := io.ReadAll(os.Stdin)
	check(err == nil && len(password) > 0)
	defer clear(password)
	const dir = ".prokyon-vault"
	conf := filepath.Join(dir, configfile.ConfDefaultName)
	dirIV := filepath.Join(dir, "gocryptfs.diriv")
	create := os.Args[1] == "create"
	if create {
		check(os.Mkdir(dir, 0700) == nil)
		check(configfile.Create(&configfile.CreateArgs{Filename: conf, Password: password,
			Creator: "interop fixture", LogN: 16, XChaCha20Poly1305: true}) == nil)
		check(os.WriteFile(dirIV, cryptocore.RandBytes(16), 0600) == nil)
	}
	key, cf, err := configfile.LoadAndDecrypt(conf, password)
	check(err == nil)
	algo, err := cf.ContentEncryption()
	check(err == nil && algo == cryptocore.BackendXChaCha20Poly1305)
	core := cryptocore.New(key, algo, algo.NonceSize*8, true)
	clear(key)
	content := contentenc.New(core, contentenc.DefaultBS)
	defer content.Wipe()
	names := nametransform.New(core.EMECipher, true, 0, true, nil, false)
	iv, err := os.ReadFile(dirIV)
	check(err == nil)
	input, err := os.ReadFile("fixture.bin")
	check(err == nil)
	if create {
		longName := strings.Repeat("a", 240) + ".bin"
		code, err := names.EncryptAndHashName(longName, iv)
		check(err == nil && nametransform.IsLongContent(code))
		full, err := names.EncryptName(longName, iv)
		check(err == nil && os.WriteFile(filepath.Join(dir, code+".name"), []byte(full), 0600) == nil)
		header := contentenc.RandomHeader()
		data := header.Pack()
		for no := uint64(0); len(input) > 0; no++ {
			n := min(len(input), contentenc.DefaultBS)
			data = append(data, content.EncryptBlock(input[:n], no, header.ID)...)
			input = input[n:]
		}
		check(os.WriteFile(filepath.Join(dir, code), data, 0600) == nil)
		return
	}
	code, err := names.EncryptAndHashName("fixture.bin", iv)
	check(err == nil)
	data, err := os.ReadFile(filepath.Join(dir, code))
	check(err == nil && len(data) > contentenc.HeaderLen)
	header, err := contentenc.ParseHeader(data[:contentenc.HeaderLen])
	check(err == nil)
	data = data[contentenc.HeaderLen:]
	var plain []byte
	for no := uint64(0); len(data) > 0; no++ {
		n := min(len(data), int(content.CipherBS()))
		block, err := content.DecryptBlock(data[:n], no, header.ID)
		check(err == nil)
		plain = append(plain, block...)
		data = data[n:]
	}
	check(bytes.Equal(input, plain))
}
