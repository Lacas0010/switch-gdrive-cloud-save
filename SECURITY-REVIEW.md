# Security Review

## Scope

Review originally performed against `main` at commit `1c7edcbeaa4c264f28d5aefcf996dbf93dbbc745` (`v0.4.1`) and updated after security & QA remediations on top of `c549a9b`.

## Summary

| # | Severity | File | Lines | Vulnerability | Status |
|---|----------|------|-------|---------------|--------|
| 1 | 🟠 HIGH | `src/network/curl_session.cpp`, `src/network/updater.cpp` | 78-79, 527-528 (prior) | TLS peer and hostname verification were disabled when no local CA bundle was available. | **RESOLVED** |

## Findings & Remediations

### 1. Fallback insecure TLS — **RESOLVED**

**Previous Affected Code**

- `src/network/curl_session.cpp` (removed `0L` fallback)
- `src/network/updater.cpp` (removed duplicate TLS config and `0L` fallback)

**Remediation Applied**

- **Unconditional strict TLS & fail-closed enforcement:** Removed every `CURLOPT_SSL_VERIFYPEER = 0L` and `CURLOPT_SSL_VERIFYHOST = 0L` fallback across `src/`. `Network::applyTlsPolicy` and `Network::applyReusableCurlDefaults` in `src/network/curl_session.cpp` enforce `VERIFYPEER = 1L` and `VERIFYHOST = 2L` unconditionally and are shared across `DriveClient`, `Updater`, and `TitleResolver`.
- **Guaranteed embedded CA bundle in `romfs:/`:** Added the official Mozilla CA bundle at `gui/romfs/cacert.pem`, updated `gui/Makefile` to package `romfs` into `gdrive-sync.nro` via `elf2nro --romfsdir`, and initialized `romfsInit()` / `romfsExit()` via RAII `ScopeGuard` in `src/main.cpp`.
- **Resolution order on Switch:** Optional SD overrides (`sdmc:/config/gdrive-sync/cacert.pem`, `sdmc:/switch/gdrive-sync/cacert.pem`, `sdmc:/switch/cacert.pem`) are checked first, followed by embedded `romfs:/cacert.pem`. If no non-empty CA bundle is accessible on Switch, all OAuth, Drive API, TitleDB, and Auto-Updater requests abort fail-closed before calling `curl_easy_perform`.
- **Unit test coverage:** Verified in `tests/unit/test_tls_security.cpp` (`[security][tls]` and `[security][tls][failclosed]`).

## Known / Accepted Platform Limitations

- **Plain-text OAuth tokens on SD card:** Horizon OS provides no native encrypted keychain for third-party homebrew applications; `client_secret`, `access_token`, and `refresh_token` are stored in `sdmc:/config/gdrive-sync/config.json`. Impact is mitigated by strictly scoping OAuth access to `https://www.googleapis.com/auth/drive.file` (per-app files/folders only) and documenting revocation guidance in `README.md`.
- **Updater authenticity model:** Auto-updater verification combines strict fail-closed HTTPS/TLS against GitHub Releases/Objects with streaming `.nro.sha256` digest + `NRO0` header validation, rather than offline asymmetric public-key signing.

## Resolved in v0.4.1 & Post-v0.4.1 Remediation

- **TLS fail-closed & `romfs:/cacert.pem`:** Eliminated insecure TLS downgrade paths and embedded CA certificates into the `.nro`.
- **QA `-Werror=unused-result` fixed:** Checked `std::fread` / `std::fwrite` return values in `tests/unit/test_zip_slip.cpp` (`readFileText`) and desktop mock paths in `src/core/sync_engine.cpp`, and enforced `-Werror=unused-result` in `tests/run_tests.py`.
- **Zip Slip hardening:** ZIP extraction pre-scans and validates all entry paths before creating directories or opening files, rejecting traversal segments, backslashes, null bytes, drive/device prefixes, and prefix collisions.
- **Auto-Updater SHA-256:** Requires `.nro.sha256` asset and validates the downloaded binary in streaming mode alongside `NRO0` header and exact size checks.
- **Legacy cleanup & format safety:** Removed dead files in `source/` and `gui/source/`, and replaced fragile `snprintf` usage with bounded-safe construction (`-Werror=format-truncation`).

## Quality Gate Status

- **Stage 1 (Strict C++20 `-O2 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror -Werror=format-truncation -Werror=unused-result`):** 24/24 files in `src/` passed with 0 errors and 0 warnings.
- **Stage 2 (Catch2 C++20 `-Werror`):** `unit_core` (38/38 test cases, 632/632 assertions) and `unit_ui_cache` (2/2 test cases, 152/152 assertions) passed.
- **Stage 3 (Pytest Integration & Workflow YAML Validation):** 17 passed, 1 skipped (`test_live_gdrive_api_if_credentials_available`, requires live credentials).
- **CI Build Readiness:** `gui/Makefile` packages `gui/romfs/cacert.pem` automatically via `elf2nro --romfsdir`; existing `.github/workflows/{build,test,release}.yml` require no breaking adjustments.
