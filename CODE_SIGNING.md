# Code signing policy

CACT intends to apply for free code signing by [SignPath.io](https://signpath.io/)
with a certificate provided by [SignPath Foundation](https://signpath.org/).
Enrollment is pending; this statement does not claim that CACT has been approved
or that v0.2.4 or previous releases are signed. The v0.2.4 release workflow does
not receive the SignPath API token. Update the explicit tag and review policy in
a later version before enabling production signing.

- Maintainer, committer, reviewer and release approver: [kwhbw54](https://github.com/kwhbw54).
  External contributions require maintainer review. Every signing request requires
  manual approval by the release approver in SignPath; GitHub and SignPath MFA are required.
- The sole source repository is [kwhbw54/codex-anima-translator](https://github.com/kwhbw54/codex-anima-translator).
  Only builds of reviewed release tags on GitHub-hosted runners are eligible.
- Sign only CACT-built executables and CACT-specific generated setup/uninstaller
  if accepted by SignPath. Do not sign independently produced upstream DLLs,
  Python, Tesseract, or Npcap. Npcap is a proprietary, user-provided external
  runtime dependency; CACT does not bundle, redistribute, install, or sign it.
  Disclose this distinction in the Foundation application and obtain confirmation
  of eligibility before production signing. No signing on PR or branch CI.
- Validate originating release tag, all signatures and timestamp, installed
  files and uninstall, and calculate checksums **after** signing.
- v0.2.4 is an explicitly unsigned pre-enrollment release, not a fallback after
  failed signing. Installation tests and automated source/inventory checks remain
  mandatory. The maintainer deferred additional manual third-party license review
  for v0.2.2, v0.2.3, and v0.2.4 only. Production signing still requires completed source
  and license review.
  After enrollment, a separate versioned release must explicitly enable signing;
  if approval or signature verification fails, do not publish or fall back to unsigned artifacts.
- [Privacy policy](PRIVACY.md) and [third-party notices / source audit](THIRD_PARTY.md).
- Report suspected signing abuse to the maintainer and cooperate with SignPath Foundation's review.


## Configuration after approval

Use a SignPath project restricted to this repository, GitHub-hosted builds and
reviewed release tags, with manual approval required. Configure three immutable
artifact configurations and the permitted product name/version metadata for
CACT-built payload files, the generated uninstaller and the installer. The
artifact roots are ZIP archives; exact allowed filenames are
`CACT-Windows-Prototype.exe`, `cact-windows-chat-capture.exe`,
`CACT-Uninstaller.exe` and `CACT-Windows-x64-Setup.exe`.
Only configure the uninstaller and installer policies if SignPath confirms their
eligibility.

GitHub repository variables: `SIGNPATH_ORGANIZATION_ID`,
`SIGNPATH_PROJECT_SLUG`, `SIGNPATH_POLICY_SLUG`, `SIGNPATH_PAYLOAD_CONFIG`,
`SIGNPATH_UNINSTALL_CONFIG`, `SIGNPATH_INSTALLER_CONFIG`,
`SIGNPATH_SIGNER_SUBJECT` (exact certificate subject supplied by SignPath) and
`CACT_V024_SOURCE_REVIEW_SHA` (see third-party audit; required for the gated signing path).
The submitter-only API token must be configured as the GitHub Actions secret
`SIGNPATH_API_TOKEN`; never put its value in code, logs or documentation.
Enforce a protected release tag policy and restrict secret access; do not enable
the production signing path until enrollment, dependency review, and signing
configuration have been verified.
