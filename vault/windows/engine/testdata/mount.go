// Linux integration fixture for the shared vault format. Invoked only by
// linux_mount.py in a disposable working directory, never shipped in the app.
package main

import (
	"io"
	"os"
	"path/filepath"

	"prokyon.local/windows/engine"
)

func must(err error) {
	if err != nil {
		panic(err)
	}
}

func main() {
	password, err := io.ReadAll(io.LimitReader(os.Stdin, 128))
	must(err)
	root, err := os.Getwd()
	must(err)
	if len(os.Args) != 2 || len(password) < 15 || filepath.Dir(root) != "/tmp" {
		os.Exit(2)
	}
	parent := filepath.Join(root, "parent")
	if os.Args[1] == "create" {
		must(engine.Create(parent, string(password)))
	}
	v, err := engine.Open(parent, string(password))
	must(err)
	defer v.Close()
	switch os.Args[1] {
	case "create", "write":
		must(v.Mkdir(nil, "Windows"))
		names, err := os.ReadDir(filepath.Join(root, "source"))
		must(err)
		for _, entry := range names {
			must(v.Import([]string{"Windows"}, filepath.Join(root, "source", entry.Name())))
		}
	case "read":
		items, err := v.List([]string{"Linux"})
		must(err)
		for _, entry := range items {
			must(v.Export([]string{"Linux"}, entry.Name, filepath.Join(root, "result", entry.Name)))
		}
	default:
		os.Exit(2)
	}
}
