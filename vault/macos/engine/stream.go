package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"errors"
	"io"
	"os"
	"syscall"

	"github.com/hanwen/go-fuse/v2/fuse"
	"github.com/rfjakob/gocryptfs/v2/internal/fusefrontend"
	"golang.org/x/sys/unix"
)

var errStreamMismatch = errors.New("file content or length changed during transfer")

// The caller retains its pinned descriptor. Only the duplicate belongs to
// gocryptfs. Releasing the last view also drops the cached file ID.
func withCipherView(root *fusefrontend.RootNode, file *os.File, use func(*fusefrontend.File) error) (err error) {
	conn, err := file.SyscallConn()
	if err != nil {
		return err
	}
	var fd int
	var dupErr error
	if err := conn.Control(func(raw uintptr) {
		fd, dupErr = unix.FcntlInt(raw, unix.F_DUPFD_CLOEXEC, 0)
	}); err != nil {
		return err
	}
	if dupErr != nil {
		return dupErr
	}
	view, _, errno := fusefrontend.NewFile(fd, "", root)
	if errno != 0 {
		unix.Close(fd)
		return errno
	}
	defer func() {
		if errno := view.Release(context.Background()); errno != 0 && err == nil {
			err = errno
		}
	}()
	return use(view)
}

func checkStreamTarget(dst *os.File, size int64) error {
	info, err := dst.Stat()
	if err != nil {
		return err
	}
	if size < 0 || !info.Mode().IsRegular() || info.Size() != 0 {
		return os.ErrInvalid
	}
	return nil
}

// FUSE returns a zero-length result at EOF. Always probe one byte there,
// including for empty files, without issuing a zero-length gocryptfs request.
func readPlainStream(root *fusefrontend.RootNode, src *os.File, size int64, consume func([]byte, int64) error) error {
	return withCipherView(root, src, func(view *fusefrontend.File) error {
		buf := make([]byte, min(max(size, 1), fuse.MAX_KERNEL_WRITE))
		defer clear(buf)
		for off := int64(0); ; {
			want := min(size-off, int64(len(buf)))
			result, errno := view.Read(context.Background(), buf[:max(want, 1)], off)
			if errno != 0 {
				return errno
			}
			data, status := result.Bytes(buf)
			var err error
			switch {
			case status != fuse.OK:
				err = syscall.Errno(status)
			case int64(len(data)) != want:
				err = errStreamMismatch
			case want > 0:
				err = consume(data, off)
			}
			result.Done()
			if err != nil || want == 0 {
				return err
			}
			off += want
		}
	})
}

func requireStreamEOF(src io.Reader, buf []byte) error {
	n, err := src.Read(buf[:1])
	if n == 0 && err == io.EOF {
		return nil
	}
	if err != nil && err != io.EOF {
		return err
	}
	return errStreamMismatch
}

// sealFile writes a private staging file. The caller controls publication and
// must discard the staging file on any error, including a failed readback.
func sealFile(root *fusefrontend.RootNode, dst *os.File, src io.ReadSeeker, size int64) error {
	if err := checkStreamTarget(dst, size); err != nil {
		return err
	}
	if _, err := src.Seek(0, io.SeekStart); err != nil {
		return err
	}
	buf := make([]byte, min(max(size, 1), fuse.MAX_KERNEL_WRITE))
	defer clear(buf)
	err := withCipherView(root, dst, func(view *fusefrontend.File) error {
		for off := int64(0); off < size; {
			chunk := buf[:min(size-off, int64(len(buf)))]
			if _, err := io.ReadFull(src, chunk); err != nil {
				return err
			}
			n, errno := view.Write(context.Background(), chunk, off)
			if errno != 0 {
				return errno
			}
			if int(n) != len(chunk) {
				return io.ErrShortWrite
			}
			off += int64(n)
		}
		return requireStreamEOF(src, buf)
	})
	if err != nil {
		return err
	}
	if err := dst.Sync(); err != nil {
		return err
	}
	if _, err := src.Seek(0, io.SeekStart); err != nil {
		return err
	}
	err = readPlainStream(root, dst, size, func(data []byte, _ int64) error {
		expected := buf[:len(data)]
		if _, err := io.ReadFull(src, expected); err != nil {
			return err
		}
		if !bytes.Equal(data, expected) {
			return errStreamMismatch
		}
		return nil
	})
	if err != nil {
		return err
	}
	return requireStreamEOF(src, buf)
}

// openFile authenticates via gocryptfs, then checks the synchronized plaintext
// staging file against a digest of the exact bytes returned by that view.
func openFile(root *fusefrontend.RootNode, src *os.File, dst *os.File, plainSize int64) error {
	if err := checkStreamTarget(dst, plainSize); err != nil {
		return err
	}
	expected := sha256.New()
	err := readPlainStream(root, src, plainSize, func(data []byte, off int64) error {
		if _, err := dst.WriteAt(data, off); err != nil {
			return err
		}
		expected.Write(data)
		return nil
	})
	if err != nil {
		return err
	}
	if err := dst.Sync(); err != nil {
		return err
	}
	actual := sha256.New()
	buf := make([]byte, min(max(plainSize, 1), fuse.MAX_KERNEL_WRITE))
	defer clear(buf)
	n, err := io.CopyBuffer(actual, io.NewSectionReader(dst, 0, plainSize), buf)
	if err != nil {
		return err
	}
	if n != plainSize || !bytes.Equal(actual.Sum(nil), expected.Sum(nil)) {
		return errStreamMismatch
	}
	info, err := dst.Stat()
	if err != nil {
		return err
	}
	if info.Size() != plainSize {
		return errStreamMismatch
	}
	return nil
}
