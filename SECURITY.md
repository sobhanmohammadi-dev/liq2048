# Security policy

## Supported versions

Only the latest release receives security fixes.

## Reporting a vulnerability

Please **do not** open a public issue. Use GitHub's private reporting:
<https://github.com/sobhanmohammadi-dev/Liq2048/security/advisories/new>

Include a description, affected version/platform and reproduction steps. You can expect an acknowledgement
within a few days and a fix or mitigation plan as soon as it is assessed.

## Threat model (v2.0.0)

Liq2048 never contacts the internet and collects no data. Its attack surface is:

| Surface | Input | Defences |
|---------|-------|----------|
| Files | `save.txt`, custom themes (`.liqtheme`), custom sounds (`.wav`/`.ogg`), fonts, `assets/lang/*.json`, dropped files | Every read has a size limit (save 4 MiB, theme 256 KiB, sound/font 8-16 MiB, default 64 MiB); strict parsers with bounds and value clamping; the OGG decoder is fuzzed and sanitizer-tested |
| LAN Battle | TCP/UDP from the local network, only while hosting or joining | One guest at a time; message size caps and strict decoding; handshake timeout; no code or file transfer; nothing is executed from the network |
| Exports | PNG screenshots, clipboard image | File names pass `platform::safeFileName` (no separators, no `..`, no hidden files); no shell is used to talk to the OS (macOS `osascript` and Linux `wl-copy`/`xclip` are started with fixed argument vectors) |
| Android | Manifest | `allowBackup=false`, no cleartext traffic, only `VIBRATE` + local-network permissions |
| Build | Native binaries | Stack protector, `_FORTIFY_SOURCE=2`, PIE, full RELRO, non-executable stack; MSVC `/GS /guard:cf`, ASLR and DEP |
| Touch | Fingers, mouse | A finger the system takes away never leaves the pointer stuck; a second finger never produces a click |

Not covered: vulnerabilities inside SDL2, SDL2_ttf or the platform's own libraries (update those), and a hostile
player on the LAN who only wants to disconnect a Battle (the connection is not authenticated or encrypted).

## Scope notes

Liq2048 is an offline game: it makes no network connections and collects no data. The realistic attack
surface is local file parsing (the `save.txt` progress file and `assets/lang/*.json`, `assets/fonts`,
`assets/lang`) and the third-party libraries it links (SDL2, SDL2_ttf).
