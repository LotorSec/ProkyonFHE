// Linux adapter for synthetic host tests. The shipped binaries target Windows.
package desktop

import (
	"os"

	"prokyon.local/windows/engine"
)

func localVolume(string) bool          { return true }
func validPathLength(path string) bool { return len(path) < 4096 }
func checkAttributes(path string) error {
	st, err := os.Lstat(path)
	if err != nil {
		return errLocation
	}
	if st.Mode()&os.ModeSymlink != 0 {
		return engine.ErrReparse
	}
	return nil
}

func openDirectory(path string) (*os.File, error) {
	st, err := os.Lstat(path)
	if err != nil || !st.IsDir() {
		return nil, errLocation
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, errLocation
	}
	return f, nil
}
func makeDirectory(path string) error { return os.Mkdir(path, 0700) }
