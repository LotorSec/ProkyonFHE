package main

import (
	"bytes"
	"encoding/json"
	"os"
	"path/filepath"

	"github.com/rfjakob/gocryptfs/v2/internal/configfile"
	"github.com/rfjakob/gocryptfs/v2/internal/contentenc"
	"github.com/rfjakob/gocryptfs/v2/internal/cryptocore"
	"github.com/rfjakob/gocryptfs/v2/internal/fusefrontend"
	"github.com/rfjakob/gocryptfs/v2/internal/nametransform"
	"github.com/rfjakob/gocryptfs/v2/internal/tlog"
	"golang.org/x/sys/unix"
)

type vault struct {
	parent string
	fd     int
	conf   unix.Stat_t
	iv     []byte
	enc    *contentenc.ContentEnc
	names  *nametransform.NameTransform
	root   *fusefrontend.RootNode
}

func (v *vault) close() { v.enc.Wipe(); unix.Close(v.fd) }

func unlock(fd int, pw []byte) ([]byte, unix.Stat_t, error) {
	raw, st, err := metadata(fd, config, 65536)
	var cf configfile.ConfFile
	if err != nil || json.Unmarshal(raw, &cf) != nil {
		return nil, st, unsupported
	}
	k := cf.ScryptObject
	if cf.Version != 2 || len(cf.EncryptedKey) != 64 || len(k.Salt) != 32 ||
		(k.N != 65536 && k.N != 131072) || k.R != 8 || k.P != 1 || k.KeyLen != 32 ||
		cf.LongNameMax != 0 || cf.FIDO2 != nil || len(cf.FeatureFlags) != 6 ||
		!cf.IsFeatureFlagSet(configfile.FlagHKDF) || !cf.IsFeatureFlagSet(configfile.FlagGCMIV128) ||
		!cf.IsFeatureFlagSet(configfile.FlagDirIV) || !cf.IsFeatureFlagSet(configfile.FlagRaw64) ||
		!cf.IsFeatureFlagSet(configfile.FlagLongNames) || !cf.IsFeatureFlagSet(configfile.FlagEMENames) {
		return nil, st, unsupported
	}
	algo, err := cf.ContentEncryption()
	if err != nil || algo != cryptocore.BackendGoGCM {
		return nil, st, unsupported
	}
	key, err := cf.DecryptMasterKey(pw)
	tlog.Warn.Enabled = false
	if err != nil || len(key) != 32 {
		clear(key)
		return nil, st, publicError("Could not unlock. Check the passphrase and vault.")
	}
	return key, st, nil
}

func initVault(parent int, path string, pw []byte) error {
	if _, err := statAt(parent, folder); err != unix.ENOENT {
		return unix.EEXIST
	}
	return publishFolder(parent, folder, func(fd int) error {
		// Upstream Create takes a path. This single-use init process stays in
		// the pinned staging directory and exits immediately after its reply.
		if err := unix.Fchdir(fd); err != nil {
			return err
		}
		if err := configfile.Create(&configfile.CreateArgs{Filename: config, Password: pw, LogN: 17, Creator: "Prokyon Personal (gocryptfs 2.7.0)"}); err != nil {
			return err
		}
		if err := syncMetadata(fd, config); err != nil {
			return err
		}
		key, _, err := unlock(fd, pw)
		clear(key)
		if err != nil {
			return err
		}
		if _, err = readIV(fd); err != nil {
			return err
		}
		if !localStillHere(path, parent) {
			return changed
		}
		return nil
	})
}

func openVault(parent int, path string, pw []byte) (*vault, error) {
	fd, err := unix.Openat(parent, folder, dirFlags, 0)
	if err != nil {
		return nil, unsupported
	}
	ok := false
	defer func() {
		if !ok {
			unix.Close(fd)
		}
	}()
	if !ownedDir(fd) {
		return nil, unsupported
	}
	if unix.Flock(fd, unix.LOCK_EX|unix.LOCK_NB) != nil {
		return nil, publicError("Vault busy or locking unavailable. Close other sessions first.")
	}
	iv, err := readIV(fd)
	if err != nil {
		return nil, err
	}
	key, st, err := unlock(fd, pw)
	if err != nil {
		return nil, err
	}
	defer clear(key)
	if !localStillHere(path, parent) {
		return nil, changed
	}
	core := cryptocore.New(key, cryptocore.BackendGoGCM, 128, true)
	clear(key)
	enc := contentenc.New(core, contentenc.DefaultBS)
	names := nametransform.New(core.EMECipher, true, 0, true, nil, false)
	args := fusefrontend.Args{Cipherdir: filepath.Join(path, folder), LongNames: true, NoPrealloc: true}
	v := &vault{path, fd, st, iv, enc, names, fusefrontend.NewRootNode(args, enc, names)}
	if !v.current() {
		enc.Wipe()
		return nil, changed
	}
	ok = true
	return v, nil
}

func (v *vault) current() bool {
	parent, err := localDir(v.parent)
	if err != nil {
		return false
	}
	defer unix.Close(parent)
	root, err := unix.Openat(parent, folder, dirFlags, 0)
	if err != nil {
		return false
	}
	defer unix.Close(root)
	if !sameFD(v.fd, root) || !ownedDir(parent) || !ownedDir(root) {
		return false
	}
	conf, err := statAt(v.fd, config)
	if err != nil || !unchanged(conf, v.conf) {
		return false
	}
	iv, err := readIV(root)
	return err == nil && bytes.Equal(iv, v.iv)
}

func (v *vault) plainSize(size int64) (int64, error) {
	if size < 0 {
		return 0, failed
	}
	p := v.enc.CipherSizeToPlainSize(uint64(size))
	if p > uint64(size) || v.enc.PlainSizeToCipherSize(p) != uint64(size) {
		return 0, failed
	}
	return int64(p), nil
}

// Always open a new directory handle. Readdirnames advances that handle
// only, and each subsequent operation rechecks the vault identity.
func (v *vault) walk(parts []string) (int, []byte, error) {
	if len(parts) > 64 {
		return -1, nil, invalid
	}
	if !v.current() {
		return -1, nil, changed
	}
	fd, err := unix.Openat(v.fd, ".", dirFlags, 0)
	if err != nil {
		return -1, nil, err
	}
	iv := v.iv
	for _, name := range parts {
		if !safeName(name) {
			unix.Close(fd)
			return -1, nil, invalid
		}
		code, e := v.names.EncryptAndHashName(name, iv)
		if e != nil || !existsExact(fd, code) {
			unix.Close(fd)
			return -1, nil, changed
		}
		child, e := unix.Openat(fd, code, dirFlags, 0)
		unix.Close(fd)
		if e != nil {
			return -1, nil, e
		}
		fd = child
		iv, err = readIV(fd)
		if err != nil || !ownedDir(fd) {
			unix.Close(fd)
			return -1, nil, unsupported
		}
	}
	return fd, iv, nil
}

// APFS commonly ignores case. Require an exact on-disk ciphertext name.
func existsExact(fd int, name string) bool {
	dup, err := unix.Openat(fd, ".", dirFlags, 0)
	if err != nil {
		return false
	}
	f := os.NewFile(uintptr(dup), "")
	defer f.Close()
	for {
		batch, e := f.Readdirnames(256)
		for _, n := range batch {
			if n == name {
				return true
			}
		}
		if e != nil {
			return false
		}
	}
}
