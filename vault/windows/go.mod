module prokyon.local/windows

go 1.27.5

require (
	golang.org/x/sys v0.49.0
	prokyon.local/windows/engine v0.0.0
)

require (
	github.com/rfjakob/eme v1.2.0 // indirect
	golang.org/x/crypto v0.58.0 // indirect
)

replace prokyon.local/windows/engine => ./engine
