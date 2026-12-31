package main

import "golang.org/x/sys/unix"

func exclusive(fd int, src, dst string) error {
	return unix.Renameat2(fd, src, fd, dst, unix.RENAME_NOREPLACE)
}

func exchange(fd int, src, dst string) error {
	return unix.Renameat2(fd, src, fd, dst, unix.RENAME_EXCHANGE)
}
