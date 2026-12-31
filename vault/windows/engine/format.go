// On-disk encoding adapted from gocryptfs v2.7.0, internal/{configfile,
// cryptocore,nametransform,contentenc}. See THIRD_PARTY.txt.
package engine

import (
	"bytes"
	"crypto/aes"
	"crypto/cipher"
	"crypto/hkdf"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json/v2"
	"strings"

	"github.com/rfjakob/eme"
	"golang.org/x/crypto/chacha20poly1305"
	"golang.org/x/crypto/scrypt"
)

const (
	version     = 2
	namesInfo   = "EME filename encryption"
	gcmInfo     = "AES-GCM file content encryption"
	xchachaInfo = "XChaCha20-Poly1305 file content encryption"
	longPrefix  = "gocryptfs.longname."
)

type configFile struct {
	Creator      string
	EncryptedKey []byte
	ScryptObject scryptParams
	Version      int
	FeatureFlags []string
	LongNameMax  int `json:",omitzero"`
}

type scryptParams struct {
	Salt            []byte
	N, R, P, KeyLen int
}

type format struct {
	content   cipher.AEAD
	names     *eme.EMECipher
	encoding  *base64.Encoding
	longNames bool
}

func aesBlock(secret []byte, info string) (cipher.Block, error) {
	key, err := hkdf.Key(sha256.New, secret, nil, info, 32)
	if err != nil {
		return nil, err
	}
	defer clear(key)
	return aes.NewCipher(key)
}

func contentCipher(secret []byte, xchacha bool) (cipher.AEAD, error) {
	if xchacha {
		key, err := hkdf.Key(sha256.New, secret, nil, xchachaInfo, chacha20poly1305.KeySize)
		if err != nil {
			return nil, err
		}
		defer clear(key)
		return chacha20poly1305.NewX(key)
	}
	block, err := aesBlock(secret, gcmInfo)
	if err != nil {
		return nil, err
	}
	return cipher.NewGCMWithNonceSize(block, 16)
}

// The master key always uses AES-GCM, even for XChaCha20 vaults.
// Validate all costs before scrypt allocates memory.
func (k scryptParams) wrapper(password []byte) (cipher.AEAD, error) {
	if (k.N != 1<<16 && k.N != 1<<17) || k.R != 8 || k.P != 1 || k.KeyLen != 32 || len(k.Salt) != 32 {
		return nil, errUnsupported
	}
	hash, err := scrypt.Key(password, k.Salt, k.N, k.R, k.P, k.KeyLen)
	if err != nil {
		return nil, err
	}
	defer clear(hash)
	return contentCipher(hash, false)
}

func newConfig(password []byte) ([]byte, error) {
	c := configFile{
		Creator:      "Prokyon Personal for Windows",
		Version:      version,
		ScryptObject: scryptParams{Salt: make([]byte, 32), N: 1 << 17, R: 8, P: 1, KeyLen: 32},
		FeatureFlags: []string{"HKDF", "GCMIV128", "DirIV", "EMENames", "LongNames", "Raw64"},
	}
	rand.Read(c.ScryptObject.Salt)
	wrap, err := c.ScryptObject.wrapper(password)
	if err != nil {
		return nil, err
	}
	master := make([]byte, 32)
	defer clear(master)
	rand.Read(master)
	nonce := make([]byte, wrap.NonceSize())
	rand.Read(nonce)
	// Block 0, no file ID.
	c.EncryptedKey = wrap.Seal(nonce, nonce, master, make([]byte, 8))
	data, err := json.Marshal(c)
	return append(data, '\n'), err
}

func unlock(data, password []byte) (*format, error) {
	var c configFile
	if json.Unmarshal(data, &c, json.RejectUnknownMembers(true)) != nil ||
		c.Version != version || c.LongNameMax != 0 || len(c.EncryptedKey) != 64 {
		return nil, errUnsupported
	}
	flags := make(map[string]bool)
	for _, flag := range c.FeatureFlags {
		switch flag {
		case "HKDF", "GCMIV128", "XChaCha20Poly1305", "DirIV", "EMENames", "LongNames", "Raw64":
		default:
			return nil, errUnsupported
		}
		if flags[flag] {
			return nil, errUnsupported
		}
		flags[flag] = true
	}
	xchacha := flags["XChaCha20Poly1305"]
	if !flags["HKDF"] || !flags["DirIV"] || !flags["EMENames"] || flags["GCMIV128"] == xchacha ||
		(xchacha && (!flags["LongNames"] || !flags["Raw64"])) {
		return nil, errUnsupported
	}

	wrap, err := c.ScryptObject.wrapper(password)
	if err != nil {
		return nil, err
	}
	nonce := c.EncryptedKey[:wrap.NonceSize()]
	if bytes.Equal(nonce, make([]byte, len(nonce))) {
		return nil, errUnsupported
	}
	master, err := wrap.Open(nil, nonce, c.EncryptedKey[len(nonce):], make([]byte, 8))
	if err != nil {
		return nil, errUnlock
	}
	defer clear(master)
	block, err := aesBlock(master, namesInfo)
	if err != nil {
		return nil, err
	}
	content, err := contentCipher(master, xchacha)
	if err != nil {
		return nil, err
	}
	encoding := base64.URLEncoding
	if flags["Raw64"] {
		encoding = base64.RawURLEncoding
	}
	return &format{content, eme.New(block), encoding.Strict(), flags["LongNames"]}, nil
}

// EME names use PKCS#7 framing. Names over NAME_MAX use an encrypted
// sidecar and a SHA-256 reference in the directory.
func (f *format) encode(name string, iv []byte) (code, full string) {
	padding := aes.BlockSize - len(name)%aes.BlockSize
	padded := append([]byte(name), bytes.Repeat([]byte{byte(padding)}, padding)...)
	defer clear(padded)
	full = f.encoding.EncodeToString(f.names.Encrypt(iv, padded))
	if len(full) <= 255 {
		return full, full
	}
	hash := sha256.Sum256([]byte(full))
	return longPrefix + f.encoding.EncodeToString(hash[:]), full
}

func (f *format) decode(code, full string, iv []byte) (string, error) {
	if len(full) > 344 || strings.ContainsAny(full, "\r\n") || (!f.longNames && code != full) {
		return "", errUnsupported
	}
	raw, err := f.encoding.DecodeString(full)
	if err != nil || len(raw) == 0 || len(raw) > 256 || len(raw)%aes.BlockSize != 0 {
		return "", errUnsupported
	}
	padded := f.names.Decrypt(iv, raw)
	defer clear(padded)
	pad := int(padded[len(padded)-1])
	if pad < 1 || pad > aes.BlockSize || pad >= len(padded) {
		return "", errUnsupported
	}
	name := string(padded[:len(padded)-pad])
	// Reject impossible Linux components. Windows name policy is applied
	// only after checking the encrypted name and file framing.
	if name == "." || name == ".." || strings.ContainsAny(name, "/\x00") {
		return "", errVerify
	}
	// Re-encoding validates every padding byte, the base64 encoding,
	// the short/long choice and the hash used for the sidecar.
	want, wantFull := f.encode(name, iv)
	if code != want || full != wantFull {
		return "", errVerify
	}
	return name, nil
}
