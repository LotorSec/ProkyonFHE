package engine

import (
	"bytes"
	"crypto/rand"
	"encoding/binary"
	"io"
	"os"
)

const (
	blockSize  = 4096
	headerSize = 18 // big-endian version followed by a 128-bit file ID
)

func (f *format) plainSize(size int64) (int64, error) {
	if size == 0 {
		return 0, nil
	}
	overhead := int64(f.content.NonceSize() + f.content.Overhead())
	unit := blockSize + overhead
	if size <= headerSize+overhead {
		return 0, errVerify
	}
	size -= headerSize
	full, tail := size/unit, size%unit
	if tail != 0 && tail <= overhead {
		return 0, errVerify
	}
	return full*blockSize + max(0, tail-overhead), nil
}

func atEnd(file *os.File) error {
	var b [1]byte
	n, err := file.Read(b[:])
	if n != 0 || err != io.EOF {
		return errChanged
	}
	return nil
}

func (f *format) encrypt(plain, sealed *os.File, size int64) error {
	if size == 0 {
		return atEnd(plain)
	}
	var header [headerSize]byte
	var ad [24]byte // block number || file ID
	binary.BigEndian.PutUint16(header[:], version)
	rand.Read(header[2:])
	copy(ad[8:], header[2:])
	if _, err := sealed.Write(header[:]); err != nil {
		return err
	}
	buf := make([]byte, blockSize)
	defer clear(buf)
	nonce := make([]byte, f.content.NonceSize())
	out := make([]byte, 0, blockSize+len(nonce)+f.content.Overhead())
	for i := uint64(0); size > 0; i++ {
		block := buf[:min(size, blockSize)]
		if _, err := io.ReadFull(plain, block); err != nil {
			return err
		}
		binary.BigEndian.PutUint64(ad[:], i)
		rand.Read(nonce)
		data := f.content.Seal(append(out[:0], nonce...), nonce, block, ad[:])
		if _, err := sealed.Write(data); err != nil {
			return err
		}
		size -= int64(len(block))
	}
	return atEnd(plain)
}

// Decrypt each block only after checking its framing. Reject sparse holes
// (all-zero ciphertext) because they carry no authentication tag.
func (f *format) decrypt(sealed *os.File, size int64, consume func([]byte) error) error {
	if size == 0 {
		return atEnd(sealed)
	}
	var header [headerSize]byte
	var ad [24]byte
	if _, err := io.ReadFull(sealed, header[:]); err != nil || binary.BigEndian.Uint16(header[:]) != version ||
		bytes.Equal(header[2:], ad[8:]) {
		return errVerify
	}
	copy(ad[8:], header[2:])
	n := f.content.NonceSize()
	zero := make([]byte, n)
	buf := make([]byte, blockSize+n+f.content.Overhead())
	plain := make([]byte, 0, blockSize)
	defer clear(plain[:cap(plain)])
	for i := uint64(0); size > 0; i++ {
		l := int(min(blockSize, size))
		block := buf[:l+n+f.content.Overhead()]
		if _, err := io.ReadFull(sealed, block); err != nil || bytes.Equal(block[:n], zero) {
			return errVerify
		}
		binary.BigEndian.PutUint64(ad[:], i)
		data, err := f.content.Open(plain[:0], block[:n], block[n:], ad[:])
		if err != nil || len(data) != l {
			return errVerify
		}
		if err = consume(data); err != nil {
			return err
		}
		size -= int64(l)
	}
	return atEnd(sealed)
}

// Both directions use the same readback check. The staged file is synced,
// rewound, and compared byte for byte with the source through a fresh AEAD
// pass. Neither file can have a trailing byte, even for an empty input.
func (f *format) transfer(src, dst *os.File, size int64, exporting bool) error {
	plain, sealed := src, dst
	if exporting {
		plain, sealed = dst, src
		var err error
		size, err = f.plainSize(size)
		if err != nil {
			return err
		}
		err = f.decrypt(sealed, size, func(block []byte) error {
			_, e := plain.Write(block)
			return e
		})
		if err != nil {
			return err
		}
	} else if err := f.encrypt(plain, sealed, size); err != nil {
		return err
	}
	if err := dst.Sync(); err != nil {
		return err
	}
	if _, err := sealed.Seek(0, io.SeekStart); err != nil {
		return err
	}
	if _, err := plain.Seek(0, io.SeekStart); err != nil {
		return err
	}
	actual := make([]byte, blockSize)
	defer clear(actual)
	err := f.decrypt(sealed, size, func(expected []byte) error {
		data := actual[:len(expected)]
		if _, e := io.ReadFull(plain, data); e != nil || !bytes.Equal(data, expected) {
			return errVerify
		}
		return nil
	})
	if err != nil {
		return err
	}
	return atEnd(plain)
}
