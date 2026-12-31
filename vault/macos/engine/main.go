// Prokyon Personal vault adapter. One process, one unlocked vault, private pipes only.
package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"log"
	"os"
	"os/signal"
	"syscall"
	"unicode/utf8"

	"github.com/rfjakob/gocryptfs/v2/internal/tlog"
	"golang.org/x/sys/unix"
)

type request struct {
	Op, Parent, Password, Name, Path, Revision string
	Text                                       *string
	Source                                     *sourceIdentity
	Dir                                        []string
}
type entry struct {
	Name   string `json:"name"`
	Folder bool   `json:"folder"`
	Size   int64  `json:"size"`
}
type reply struct {
	OK       bool     `json:"ok"`
	Error    string   `json:"error,omitempty"`
	Text     *string  `json:"text,omitempty"`
	Revision string   `json:"revision,omitempty"`
	Entries  *[]entry `json:"entries,omitempty"`
}

type publicError string

func (e publicError) Error() string { return string(e) }

const (
	invalid     publicError = "Invalid request or unsupported name."
	changed     publicError = "The file or vault changed. Lock and reopen the vault."
	unsupported publicError = "Unsupported or incomplete vault. Choose its parent folder."
	failed      publicError = "Could not verify the file. No copy was published."
)

func response(err error) reply {
	if err == nil {
		return reply{OK: true}
	}
	var safe publicError
	switch {
	case errors.As(err, &safe):
		return reply{Error: safe.Error()}
	case errors.Is(err, unix.EEXIST):
		return reply{Error: "An item already exists. Choose a different name."}
	case errors.Is(err, unix.ENOSPC):
		return reply{Error: "Not enough free space."}
	case errors.Is(err, unix.EACCES), errors.Is(err, unix.EPERM), errors.Is(err, unix.EROFS):
		return reply{Error: "Access denied. Check folder permissions and drive format."}
	default:
		return reply{Error: "Could not complete the operation. Check the file, location and available space."}
	}
}

func main() {
	if len(os.Args) != 1 {
		os.Exit(2)
	}
	unix.Umask(0077)
	if unix.Setrlimit(unix.RLIMIT_CORE, &unix.Rlimit{}) != nil {
		os.Exit(1)
	}
	log.SetOutput(io.Discard)
	tlog.Info.Enabled = false
	tlog.Debug.Enabled = false
	tlog.Warn.Enabled = false
	tlog.Fatal.Enabled = false
	tlog.Warn.Logger.SetOutput(io.Discard)
	interrupts := make(chan os.Signal, 1)
	signal.Notify(interrupts, os.Interrupt, syscall.SIGTERM, syscall.SIGHUP)
	go func() { <-interrupts; pending.cancel(); os.Exit(1) }()
	defer func() {
		if recover() != nil {
			pending.cancel()
			os.Exit(1)
		}
	}()
	serve(os.Stdin, os.Stdout)
}

func serve(in io.Reader, out io.Writer) {
	lines := bufio.NewScanner(in)
	lines.Buffer(make([]byte, 8192), 8<<20)
	enc := json.NewEncoder(out)
	var v *vault
	var editor noteEditor
	for lines.Scan() {
		var r request
		data := lines.Bytes()
		valid := utf8.Valid(data) && json.Unmarshal(data, &r) == nil
		clear(data)
		if !valid {
			enc.Encode(response(invalid))
			return
		}
		if v == nil {
			var err error
			v, err = start(&r)
			if v != nil {
				defer v.close()
			}
			if enc.Encode(response(err)) != nil || v == nil {
				return
			}
			continue
		}
		result := v.run(&r, &editor)
		r = request{}
		if enc.Encode(result) != nil {
			return
		}
	}
}

func start(r *request) (*vault, error) {
	pass := []byte(r.Password)
	r.Password = ""
	defer clear(pass)
	if (r.Op != "open" && r.Op != "init") || len(bytes.TrimSpace(pass)) == 0 ||
		len(pass) > 255 || bytes.ContainsAny(pass, "\r\n\x00") || !utf8.Valid(pass) ||
		(r.Op == "init" && utf8.RuneCount(pass) < 15) {
		return nil, publicError("Check the passphrase. New vaults require at least 15 characters and at most 255 UTF-8 bytes.")
	}
	p, err := localDir(r.Parent)
	if err != nil {
		return nil, err
	}
	defer unix.Close(p)
	if !ownedDir(p) {
		return nil, publicError("Choose a folder you own without group or public write access.")
	}
	if r.Op == "init" {
		return nil, initVault(p, r.Parent, pass)
	}
	return openVault(p, r.Parent, pass)
}
