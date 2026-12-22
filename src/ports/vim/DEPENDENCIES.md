# Vim 9.1.0000: source and dependency inventory

Source: the Git commit pinned in `source_lock.json`. A glibc huge candidate
has been cross-configured and guest-tested in bounded terminal and file cases.
The full terminal feature matrix remains open. `src/auto/configure` SHA-256
`cf3f66e842305a749506e9479faab39162105b1c018f8142aed2145d18d3224d`;
`src/Makefile` SHA-256
`ad798d5b1ae96e686c922219bbeaf868336771f37f81285f49b21772d276b604`.

| Dependency | Pinned candidate / boundary | Qualification |
|---|---|---|
| Vim source and runtime | Git commit in source_lock, including runtime and bundled code | All 2,438 runtime files match the locked source archive and the combined package passed a bounded guest install; individual member license review remains open |
| Terminal capability library | XOS ncursesw 6.5: `src/ports/ncurses/source_lock.json` | Static glibc link and bounded 24×80 Vim guest interaction passed |
| C runtime | glibc 2.44 static SDK, bound by the package profile and build receipt | Tested on the matching guest; not full POSIX; the earlier newlib candidate is not the combined package |
| Compiler, binutils, make and SDK | XOS glibc SDK and toolchain | Exact input identities are recorded per candidate; the independent release rebuild remains to be qualified |
| libvterm, xdiff | Bundled in the pinned Vim source | Feature-dependent; member license and target behavior pending |
| Lua, Perl, Python, Ruby, Tcl, MzScheme, GUI and related libraries | Configure exposes optional integrations | Versions, availability, and inclusion in the complete target feature matrix not yet decided; not declared satisfied |
| Terminal, files, process, signals and locale | XOS public interfaces | Requires source call-path audit, cross-configuration and guest probes; not claimed complete |

Upstream `LICENSE.upstream` is copied verbatim. Modified distribution and all
bundled components require review of their actual conditions and notices.
The selected old baseline does not assert current security fixes. A successful
build or narrow configuration cannot qualify the full Vim feature goal.
