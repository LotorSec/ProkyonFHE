package main

import (
	"bytes"
	_ "embed"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"

	"golang.org/x/sys/windows"
)

//go:embed Prokyon.msi
var payload []byte

// Set from an independent digest of the finished MSI at build time.
var payloadSHA256 string

func message(s string, style uint32) int32 {
	title, _ := windows.UTF16PtrFromString("Prokyon setup")
	body, _ := windows.UTF16PtrFromString(s)
	choice, _ := windows.MessageBox(0, body, title, style)
	return choice
}

func main() {
	if message("Install the Prokyon Windows preview for this account?\n\nSetup adds a Start Menu shortcut. Remove the app later in Settings > Apps. Use a backed-up test vault first.", windows.MB_YESNO|windows.MB_ICONQUESTION) != 6 {
		return
	}
	if err := install(); err != nil {
		message(err.Error(), windows.MB_ICONERROR)
		os.Exit(1)
	}
	message("Prokyon is installed. Open Prokyon from the Start Menu.", windows.MB_ICONINFORMATION)
}

func install() error {
	if err := verify(bytes.NewReader(payload), payloadSHA256); err != nil {
		return err
	}
	local, err := windows.KnownFolderPath(windows.FOLDERID_LocalAppData, 0)
	if err != nil {
		return err
	}
	menu, err := windows.KnownFolderPath(windows.FOLDERID_Programs, 0)
	if err != nil {
		return err
	}
	if err = vacant(filepath.Join(local, "Programs", "Prokyon")); err != nil {
		return err
	}
	if err = vacant(filepath.Join(menu, "Prokyon.lnk")); err != nil {
		return err
	}

	system, err := windows.GetSystemDirectory()
	if err != nil {
		return err
	}
	dir, err := os.MkdirTemp("", "Prokyon-")
	if err != nil {
		return err
	}
	defer os.Remove(dir)
	path := filepath.Join(dir, "Prokyon.msi")
	out, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return err
	}
	defer os.Remove(path)
	_, err = out.Write(payload)
	if closeErr := out.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}

	// Verify the bytes on disk and deny writes or deletion until msiexec exits.
	name, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	h, err := windows.CreateFile(name, windows.GENERIC_READ, windows.FILE_SHARE_READ, nil, windows.OPEN_EXISTING, windows.FILE_ATTRIBUTE_NORMAL, 0)
	if err != nil {
		return err
	}
	file := os.NewFile(uintptr(h), path)
	defer file.Close()
	if err = verify(file, payloadSHA256); err != nil {
		return err
	}
	cmd := exec.Command(filepath.Join(system, "msiexec.exe"), "/i", path, "/qb", "/norestart")
	cmd.Dir = system
	if err = cmd.Run(); err != nil {
		var exit *exec.ExitError
		if errors.As(err, &exit) {
			switch exit.ExitCode() {
			case 1602:
				return errors.New("Installation was canceled.")
			case 3010:
				return nil
			}
		}
		return fmt.Errorf("Windows Installer could not complete setup (%w).", err)
	}
	return nil
}
