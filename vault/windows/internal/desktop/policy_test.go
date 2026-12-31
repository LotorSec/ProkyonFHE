package desktop

import (
	"strings"
	"testing"
	"time"
)

func TestIdleLimit(t *testing.T) {
	last := time.Unix(100, 0)
	for delta, expired := range map[time.Duration]bool{-time.Second: true, 0: false, IdleLimit - time.Second: false, IdleLimit: true, 24 * time.Hour: true} {
		if Expired(last, last.Add(delta)) != expired {
			t.Errorf("idle %s", delta)
		}
	}
}

func TestPassword(t *testing.T) {
	long := strings.Repeat("星", 85)
	for _, s := range []string{long, "a synthetic password"} {
		if err := CheckPassword(s, s, true); err != nil {
			t.Error(err)
		}
	}
	if err := CheckPassword("old", "", false); err != nil {
		t.Error(err)
	}
	for _, s := range []string{"", long + "x", strings.Repeat("星", 14), "synthetic passphrase\n"} {
		if CheckPassword(s, s, true) == nil {
			t.Error("invalid passphrase accepted")
		}
	}
	if CheckPassword(long, long+" ", true) == nil {
		t.Error("confirmation ignored")
	}
}

func TestNames(t *testing.T) {
	for _, s := range []string{"", ".", "..", "../escape", "a\\b", "C:secret", "\\\\host", "NUL.txt", "LPT¹", "Con .txt", "file:stream", "a.", "name ", "a\x00b", "a\u202eb", ".Prokyon-vault"} {
		if ValidName(s) {
			t.Errorf("accepted %q", s)
		}
	}
	for _, s := range []string{"Résumé & notes.txt", "文書", "demo.pqk", "Comet", "lpt10"} {
		if !ValidName(s) {
			t.Errorf("rejected %q", s)
		}
	}
}

func TestSizes(t *testing.T) {
	for n, want := range map[int64]string{0: "0 bytes", 1: "1 byte", 1024: "1.0 KiB", 12345678: "11.8 MiB"} {
		if got := Size(n); got != want {
			t.Errorf("%d: %s", n, got)
		}
	}
}

func TestListNotice(t *testing.T) {
	for count, want := range map[int]string{0: "originals", 1: "1 incompatible item.", 42: "42 incompatible items."} {
		if notice := ListNotice(count); !strings.Contains(notice, want) {
			t.Errorf("skipped %d: %s", count, notice)
		}
	}
}
