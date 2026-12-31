package desktop

import (
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"

	"prokyon.local/windows/engine"
)

const (
	maxItems  = 10000
	maxLevels = 64
)

var (
	errLocation    = errors.New("Choose a private local folder without links, vault internals or reserved names.")
	errLimit       = errors.New("Folder copies support up to 10,000 items including the selected folder and 64 vault folder levels.")
	errHidden      = errors.New("The folder contains a hidden item. Choose a copy without hidden items.")
	errCollision   = errors.New("Two items have the same Windows name. Rename one of them in the source before copying.")
	errStopped     = errors.New("The transfer was stopped.")
	errChanged     = errors.New("The source folder changed during the transfer.")
	errDestination = errors.New("Choose a writable destination without an existing copy.")
)

// BlockedItem separates a potentially private name from the explanation so
// the UI can clear the name on lock, even if an error dialog is still open.
type BlockedItem struct {
	Item  string
	Cause error
}

func (e *BlockedItem) Error() string { return fmt.Sprintf("%q: %v", e.Item, e.Cause) }
func (e *BlockedItem) Unwrap() error { return e.Cause }

type transfer struct {
	v      *engine.Vault
	export bool
	depth  int
	left   int
	stop   <-chan struct{}
}

type folderPlan struct {
	entries []engine.Entry
	folders map[string]*folderPlan
}

// CopyFolder checks the entire source tree before creating anything. A
// subsequent failure never removes results already published by the engine.
func CopyFolder(v *engine.Vault, dir []string, path string, export bool, stop <-chan struct{}) error {
	if !filepath.IsAbs(path) || filepath.Clean(path) != path || !localVolume(path) {
		return errLocation
	}
	parent := filepath.Dir(path)
	root := filepath.VolumeName(path) + string(filepath.Separator)
	if path == root || (export && parent == root) {
		return engine.ErrDriveRoot
	}
	// Keep all local ancestors pinned during both passes. Windows handles
	// deny rename/delete sharing and reject reparse points and short aliases.
	if parent != root {
		current := root
		for _, part := range strings.Split(parent[len(root):], string(filepath.Separator)) {
			current = filepath.Join(current, part)
			f, err := pin(current)
			if err != nil {
				return &BlockedItem{part, err}
			}
			defer f.Close()
		}
	}
	t := transfer{v: v, export: export, depth: len(dir), left: maxItems - 1, stop: stop}
	name := filepath.Base(path)
	if !ValidName(name) || !validPathLength(path) {
		return &BlockedItem{name, errLocation}
	}
	if export {
		if _, err := os.Lstat(path); !os.IsNotExist(err) {
			return &BlockedItem{name, errDestination}
		}
	} else if err := v.CheckNewItem(dir, name); err != nil {
		return &BlockedItem{name, err}
	}
	plan, err := t.preflight(dir, path)
	if err != nil {
		return err
	}
	if err := t.copy(dir, path, plan); err != nil {
		return copyFailure(err)
	}
	return nil
}

// Keep the warning in the name-free message even when the status bar
// reports a specific item. Names should disappear when the vault locks.
func copyFailure(err error) error {
	const warning = "\n\nFolder copies can be partial. Check the destination before retrying."
	var blocked *BlockedItem
	if errors.As(err, &blocked) {
		return &BlockedItem{blocked.Item, fmt.Errorf("%w"+warning, blocked.Cause)}
	}
	return fmt.Errorf("%w"+warning, err)
}

func pin(path string) (*os.File, error) {
	if !ValidName(filepath.Base(path)) {
		return nil, errLocation
	}
	f, err := openDirectory(path)
	if err != nil {
		return nil, err
	}
	for _, marker := range []string{"gocryptfs.conf", "gocryptfs.diriv"} {
		if _, err = os.Lstat(filepath.Join(path, marker)); !os.IsNotExist(err) {
			f.Close()
			return nil, errLocation
		}
	}
	return f, nil
}

func (t *transfer) stopped() bool {
	select {
	case <-t.stop:
		return true
	default:
		return false
	}
}

// readFolder leaves a local source directory pinned until its caller returns.
// The strict vault listing refuses unreadable or incompatible items.
func (t *transfer) readFolder(next []string, path string, limit int) ([]engine.Entry, *os.File, error) {
	if t.export {
		entries, err := t.v.List(next)
		if err == nil && len(entries) > limit {
			err = errLimit
		}
		return entries, nil, err
	}
	if err := checkAttributes(path); err != nil {
		return nil, nil, err
	}
	f, err := pin(path)
	if err != nil {
		return nil, nil, err
	}
	children, err := f.ReadDir(limit + 1)
	if err != nil && err != io.EOF {
		f.Close()
		return nil, nil, errLocation
	}
	if len(children) > limit {
		f.Close()
		return nil, nil, errLimit
	}
	entries := make([]engine.Entry, 0, len(children))
	for _, child := range children {
		entries = append(entries, engine.Entry{Name: child.Name(), Folder: child.IsDir()})
	}
	slices.SortFunc(entries, func(a, b engine.Entry) int { return strings.Compare(a.Name, b.Name) })
	return entries, f, nil
}

func (t *transfer) preflight(dir []string, path string) (*folderPlan, error) {
	if t.stopped() {
		return nil, errStopped
	}
	name := filepath.Base(path)
	next := append(dir, name)
	item := strings.Join(next[t.depth:], string(filepath.Separator))
	if len(dir) >= maxLevels {
		return nil, &BlockedItem{item, errLimit}
	}
	entries, f, err := t.readFolder(next, path, t.left)
	if err != nil {
		return nil, &BlockedItem{item, err}
	}
	if f != nil {
		defer f.Close()
	}
	t.left -= len(entries)
	plan := &folderPlan{entries, make(map[string]*folderPlan)}
	seen := make(map[string]bool, len(entries))
	for _, e := range entries {
		if t.stopped() {
			return nil, errStopped
		}
		blocked := func(err error) error {
			return &BlockedItem{item + string(filepath.Separator) + e.Name, err}
		}
		if !t.export && !engine.ValidNewName(e.Name) {
			return nil, blocked(errors.New("Use a visible, supported name of at most 175 UTF-8 bytes."))
		}
		child := filepath.Join(path, e.Name)
		if !ValidName(e.Name) || !validPathLength(child) {
			return nil, blocked(errLocation)
		}
		key := strings.ToUpper(e.Name)
		if seen[key] {
			return nil, blocked(errCollision)
		}
		seen[key] = true
		if e.Folder {
			plan.folders[e.Name], err = t.preflight(next, child)
			if err != nil {
				return nil, err
			}
		} else if !t.export {
			// The local parent is pinned and the child name has been validated.
			// Detect a junction before attempting a non-directory open.
			if err := checkAttributes(child); err != nil {
				return nil, blocked(err)
			}
			if err := engine.CheckImportSource(child); err != nil {
				return nil, blocked(err)
			}
		}
	}
	return plan, nil
}

// CheckImportSource includes Windows hidden attributes in the import policy.
func CheckImportSource(path string) error {
	if err := engine.CheckImportSource(path); err != nil {
		return err
	}
	return checkAttributes(path)
}

func (t *transfer) copy(dir []string, path string, plan *folderPlan) error {
	if t.stopped() {
		return errStopped
	}
	name := filepath.Base(path)
	next := append(dir, name)
	entries, f, err := t.readFolder(next, path, len(plan.entries))
	if err != nil {
		return err
	}
	if f != nil {
		defer f.Close()
	}
	if !slices.Equal(entries, plan.entries) {
		return errChanged
	}
	if t.stopped() {
		return errStopped
	}
	if t.export {
		if err := makeDirectory(path); err != nil {
			return errDestination
		}
		dest, err := pin(path)
		if err != nil {
			return err
		}
		defer dest.Close()
	} else if err := t.v.Mkdir(dir, name); err != nil {
		return err
	}
	for _, e := range plan.entries {
		if t.stopped() {
			return errStopped
		}
		child := filepath.Join(path, e.Name)
		switch {
		case e.Folder:
			if err = t.copy(next, child, plan.folders[e.Name]); err != nil {
				return err
			}
			continue
		case t.export:
			err = t.v.Export(next, e.Name, child)
		default:
			if err = checkAttributes(child); err == nil {
				err = t.v.Import(next, child)
			}
		}
		if err != nil {
			return &BlockedItem{filepath.Join(filepath.Join(next[t.depth:]...), e.Name), err}
		}
	}
	return nil
}
