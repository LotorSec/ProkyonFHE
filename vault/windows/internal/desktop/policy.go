// Package desktop holds the Windows client's platform-independent decisions.
package desktop

import (
	"errors"
	"fmt"
	"strings"
	"time"
	"unicode/utf8"

	"prokyon.local/windows/engine"
)

const IdleLimit = 15 * time.Minute

// Use elapsed wall time too, so time spent suspended counts on platforms
// whose monotonic clock stops during sleep.
func Expired(last, now time.Time) bool {
	elapsed := now.Round(0).Sub(last.Round(0))
	return elapsed < 0 || elapsed >= IdleLimit || now.Sub(last) >= IdleLimit
}

func CheckPassword(password, confirmation string, create bool) error {
	if strings.TrimSpace(password) == "" || len(password) > 255 || !utf8.ValidString(password) ||
		strings.ContainsAny(password, "\x00\n\r") {
		return errors.New("Enter a passphrase of up to 255 UTF-8 bytes on one line.")
	}
	if create {
		if utf8.RuneCountInString(password) < 15 {
			return errors.New("Use at least 15 characters for a new passphrase.")
		}
		if password != confirmation {
			return errors.New("The passphrases do not match. Enter them again.")
		}
	}
	return nil
}

// ValidName includes existing vault entries with supported long names.
// Creation and import use the stricter engine.ValidNewName.
func ValidName(s string) bool { return engine.ValidName(s) }

func ListNotice(skipped int) string {
	switch skipped {
	case 0:
		return "Imports leave readable originals. Exported copies stay outside the vault after it locks."
	case 1:
		return "Skipped 1 incompatible item. Export supported items individually or open this vault on Linux."
	default:
		return fmt.Sprintf("Skipped %d incompatible items. Export supported items individually or open this vault on Linux.", skipped)
	}
}

func Size(n int64) string {
	if n < 0 {
		return "Unknown"
	}
	if n == 1 {
		return "1 byte"
	}
	if n < 1024 {
		return fmt.Sprintf("%d bytes", n)
	}
	x := float64(n)
	for _, unit := range []string{"KiB", "MiB", "GiB", "TiB", "PiB", "EiB"} {
		x /= 1024
		if x < 1024 {
			return fmt.Sprintf("%.1f %s", x, unit)
		}
	}
	return "Unknown"
}
