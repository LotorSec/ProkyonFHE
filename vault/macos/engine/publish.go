package main

import (
	"crypto/rand"
	"github.com/rfjakob/gocryptfs/v2/internal/nametransform"
	"golang.org/x/sys/unix"
	"os"
	"sync"
)

// Only one operation is in flight. On lock, remove our own unpublished
// staging inode, including an in-progress plaintext export.
type stageGuard struct {
	sync.Mutex
	parent int
	name   string
	id     unix.Stat_t
}

var pending stageGuard

func (s *stageGuard) cancel() {
	s.Lock()
	defer s.Unlock()
	if s.name != "" {
		if current, err := statAt(s.parent, s.name); err == nil && same(current, s.id) {
			unix.Unlinkat(s.parent, s.name, 0)
		}
		s.name = ""
	}
}

func publishFile(parent int, name string, write func(*os.File) error) error {
	return stageFile(parent, write, func(temp string, _ unix.Stat_t) error {
		if err := exclusive(parent, temp, name); err != nil {
			return err
		}
		return syncPublished(parent)
	})
}

func stageFile(parent int, write func(*os.File) error, commit func(string, unix.Stat_t) error) error {
	temp := stagePrefix + rand.Text()
	pending.Lock()
	fd, err := unix.Openat(parent, temp, unix.O_CREAT|unix.O_EXCL|unix.O_RDWR|fileFlags, 0600)
	if err != nil {
		pending.Unlock()
		return err
	}
	f := os.NewFile(uintptr(fd), "")
	defer f.Close()
	if err = unix.Fstat(fd, &pending.id); err != nil {
		pending.Unlock()
		return err
	}
	pending.parent, pending.name = parent, temp
	pending.Unlock()
	defer pending.cancel()
	if err = write(f); err != nil {
		return err
	}
	pending.Lock()
	defer pending.Unlock()
	st, err := statAt(parent, temp)
	if err != nil || pending.name != temp || !same(st, pending.id) || st.Nlink != 1 {
		return changed
	}
	return commit(temp, st)
}

func syncPublished(fd int) error {
	if unix.Fsync(fd) != nil {
		return publicError("Saved, but disk sync failed. Check the destination before continuing.")
	}
	return nil
}

func publishFolder(parent int, name string, prepare func(int) error) error {
	temp := stagePrefix + rand.Text()
	if err := unix.Mkdirat(parent, temp, 0700); err != nil {
		return err
	}
	fd, err := unix.Openat(parent, temp, dirFlags, 0)
	if err != nil {
		return err
	}
	defer unix.Close(fd)
	// Preserve a private unfinished directory on failure, as on Linux.
	if err = nametransform.WriteDirIVAt(fd); err != nil {
		return err
	}
	if err = syncMetadata(fd, ivFile); err != nil {
		return err
	}
	if err = prepare(fd); err != nil {
		return err
	}
	if err = unix.Fsync(fd); err != nil {
		return err
	}
	var st unix.Stat_t
	at, err := statAt(parent, temp)
	if err != nil || unix.Fstat(fd, &st) != nil || !same(at, st) {
		return changed
	}
	if err = exclusive(parent, temp, name); err != nil {
		return err
	}
	return syncPublished(parent)
}
