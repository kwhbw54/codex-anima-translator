# Third-party software and source availability

CACT's own source is GPL-3.0-only. Independent dependencies keep their own
licenses. The following is a **pre-release audit**, not a declaration that all
transitive packages or all externally hosted services have been cleared.

| Component | License / boundary | Distribution and required evidence |
| --- | --- | --- |
| Qt 6 Core, Network, Quick, QML, SQL, plugins | GPLv3 or LGPLv3, plus component-specific terms | Windows DLLs and QML bundled; Linux system packages. Preserve notices and provide the exact corresponding source for distributed copyleft binaries, including MSYS2 patches and build instructions. [Qt licensing](https://doc.qt.io/qt-6/licensing.html) |
| GCC / MinGW-w64 / winpthreads | GPL with GCC runtime exception and permissive licenses, package-specific | Windows runtime DLLs bundled. Verify individual copyright files, exact source versions and applicable runtime exceptions. [GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.html) |
| Tesseract and language data | Apache-2.0, verify each data package | Windows bundled; Linux installed separately. Preserve notices and license. [Tesseract](https://github.com/tesseract-ocr/tesseract) |
| Leptonica, image/compression/Unicode libraries, SQLite and other transitive dependencies | Mixed permissive/copyleft terms | Review exact staged package inventory, not just direct dependencies. Provide licenses and corresponding source where required. |
| Python embedded runtime, PyJWT, cryptography, cffi, pycparser | PSF / MIT / Apache-2.0 or BSD / BSD; inspect embedded native dependencies and wheel notices | Windows runtime and wheels downloaded at pinned hashes in `cmake/windows_auth.cmake`. Preserve included notices, supplemental native and Rust dependency notices, and review bundled native code and source obligations. The official embedded Windows build contains Microsoft Distributable Code with additional, separate redistribution conditions. The installer presents the Python license including those conditions; they do not alter CACT’s GPL. Verify actual redistribution authorization before the release. [Python license](https://docs.python.org/3/license.html) |
| X11, libxcb, libpcap | Permissive licenses | Linux build/system packages; libpcap probe is not part of the Linux tarball. |
| Npcap | Proprietary, not OSS; external runtime dependency | Only SDK headers used at build time; no Npcap DLL, driver, installer or SDK is distributed in CACT. At runtime CACT loads the separately installed library. End users obtain Npcap from its official site under its own license; this is the distribution model recommended by the vendor. Npcap is outside CACT's signing scope. Confirm SDK-header terms, GPLv3 runtime interoperability and SignPath eligibility before production signing. [Npcap license](https://github.com/nmap/npcap/blob/master/LICENSE) / [vendor guidance](https://github.com/nmap/npcap#license) |
| Inno Setup 6.7.4 | Separate Inno Setup license | Compiler is a build dependency; generated setup/uninstaller include its runtime. Review terms and confirm SignPath accepts signing CACT-specific generated executables. [Inno Setup](https://jrsoftware.org/inno-setup) |
| Local AI engines/models, cloud providers, game | Separate external services and user-installed products | Not part of the installers. Their terms govern use; CACT does not relicense their software or models. |

## Npcap boundary

The project adopts GPL-3.0-only without an additional Npcap exception at this
stage. The separate external dependency and its proprietary status will be
disclosed in the SignPath Foundation application. Neither the absence of
redistribution nor the adoption of GPLv3 is a legal determination about
runtime interoperability; obtain clarification before production release.
Do not download or install Npcap automatically as part of the CACT installer.

## Inventory and source evidence for v0.2.2 through v0.2.4

- [v0.2.2 Windows package versions](doc/v0.2.2-windows-packages.txt)
  and [license inventory](doc/v0.2.2-windows-license-inventory.tsv), plus the
  [source manifest](doc/v0.2.2-source-manifest.json), derived from the
  successful v0.2.2 PR Windows CI inventory (run 52137626139).
- [v0.2.3 Windows package versions](doc/v0.2.3-windows-packages.txt) and
  [license inventory](doc/v0.2.3-windows-license-inventory.tsv) reflect the
  MSYS2 UCRT64 packages staged in [Windows CI run 52635104241](https://github.com/kwhbw54/codex-anima-translator/actions/runs/52635104241).
  Five versions changed since v0.2.2
  (gettext-runtime, harfbuzz, libwinpthread, ngtcp2 and zlib). Their license
  metadata is unchanged and their packages include notices. The
  [v0.2.3 source manifest](doc/v0.2.3-source-manifest.json) includes the
  updated gettext 1.0-2 source archive. Windows CI checks the staged package
  list against its digest on the release branch, the release PR and the tag.
- The [v0.2.4 source manifest](doc/v0.2.4-source-manifest.json) uses the same
  49 package versions, license inventory and 14 source archives as v0.2.3.
  Windows CI compares the SHA-256 of the staged package list with this manifest
  on the release branch, the pull request and the tag.
- Fourteen exact MSYS2 source archives were downloaded and SHA-256 recorded.
  The archives include package recipes, patches and upstream sources.
  The release workflow retrieves the reviewed archives and publishes them
  beside the binaries (not merely moving links).
- JBIG-KIT 2.2 is GPL-2.0-or-later according to the actual upstream `libjbig/jbig.c`
  notice in the exact source archive, although its MSYS2 package metadata says
  GPL-2.0. Prefer the source license notice over this ambiguous metadata.
- This product includes software developed by the FreeType Project
  (https://www.freetype.org/), used under the FreeType License.
- [Supplemental notices](doc/windows-license-notices/) cover missing MSYS2
  split-package notices, embedded Python dependencies, and the specific
  cryptography wheel's 40 Rust SBOM entries (including build-only crates).
  The CMake download hashes pin the Python distribution and wheels.
- The Python embedded package contains Microsoft VC runtime binaries and its
  license includes additional Windows-build conditions. The source packages
  and notices are evidence for review, not a legal conclusion about that
  separate redistribution license or all Qt component-specific conditions.

## Release acceptance

- Review the Windows CI `licenses/packages.txt`, `packages-versions.txt`,
  `packages-details.txt`, wheel license files and complete staged file inventory.
- For every bundled GPL/LGPL binary, identify its exact corresponding source,
  including packaging patches and build scripts. Provide it alongside the binary
  release or via a compliant equivalent-access source distribution. Do not rely on
  links to a moving upstream branch or on CACT's source tag alone.
- Record the reviewed source material and its hashes in a versioned release
  source manifest; retain access for the required period. The release workflow
  requires `doc/v0.2.4-source-manifest.json` containing
  `windows_packages_sha256` (SHA-256 of the exact staged package-version list) and
  `sources` (list of objects with `component`, HTTPS `url`, lowercase SHA-256).
  This is evidence for manual review, not automatic legal clearance.
- Do not distribute Npcap or re-sign third-party DLLs under CACT's SignPath policy.
- v0.2.2, v0.2.3, and v0.2.4 are explicitly unsigned pre-enrollment releases. Dependency/source
  obligations remain mandatory, independent of code signing. Future signed
  releases additionally require SignPath approval. Ordinary PR builds remain
  test artifacts, not formal releases.

The maintainer deferred the additional manual third-party license review for
the unsigned v0.2.2, v0.2.3, and v0.2.4 releases only. This does not establish legal
clearance. The automated dependency inventory, notices, exact source manifest
and source archive verification remain required. Before production signing the
maintainer must set the review SHA to the exact reviewed release commit after
completing the source and license review. A change in the staged MSYS2 package
versions blocks publication until the corresponding source evidence matches.
