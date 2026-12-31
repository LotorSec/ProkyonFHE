// Private build adapter. The path prefix lets this executable use the pinned
// gocryptfs internal API without forking it. This is not an upstream release.
module github.com/rfjakob/gocryptfs/v2/prokyon-desktop

go 1.27.5

require (
	github.com/hanwen/go-fuse/v2 v2.12.1-0.20261018182834-2d50fff207d7
	github.com/rfjakob/gocryptfs/v2 v2.7.0
	golang.org/x/sys v0.49.0
)

require (
	github.com/aperturerobotics/jacobsa-crypto v1.1.0 // indirect
	github.com/rfjakob/eme v1.2.0 // indirect
	golang.org/x/crypto v0.58.0 // indirect
	golang.org/x/term v0.47.0 // indirect
	golang.org/x/text v0.43.0 // indirect
)
