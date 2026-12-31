package main

import "golang.org/x/sys/unix"

func exclusive(fd int, src, dst string) error {
	return unix.RenameatxNp(fd, src, fd, dst, unix.RENAME_EXCL)
}

func exchange(fd int, src, dst string) error {
	return unix.RenameatxNp(fd, src, fd, dst, unix.RENAME_SWAP)
}
