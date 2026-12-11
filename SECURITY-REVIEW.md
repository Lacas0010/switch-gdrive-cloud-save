# Security Review

## Scope

Review performed against `main` at commit `1c7edcbeaa4c264f28d5aefcf996dbf93dbbc745` (v0.4.1).

## Summary

| # | Severity | File | Lines | Vulnerability | Confidence |
|---|----------|------|-------|---------------|------------|
| 1 | 🟠 HIGH | `src/network/curl_session.cpp`, `src/network/updater.cpp` | 78-79, 527-528 | TLS peer and hostname verification are disabled when no local CA bundle is available. | 9/10 |

## Findings

### 1. Fallback insecure TLS

**Severity:** HIGH

**Affected code**

- `src/network/curl_session.cpp:78-79`
- `src/network/updater.cpp:527-528`

**Issue**

Both network configuration paths call `CURLOPT_SSL_VERIFYPEER` and `CURLOPT_SSL_VERIFYHOST` with `0L` when neither configured CA bundle exists.

**Impact**

An on-path attacker could impersonate Google OAuth/Drive or GitHub endpoints. This could expose OAuth tokens or alter downloaded application data.

**Recommendation**

- Fail closed if no trusted CA bundle is available.
- Stop OAuth, Drive, and updater network operations until the CA bundle is restored.
- Add a signed checksum or public-key signature for updater releases, in addition to the HTTPS channel.

## Resolved in v0.4.1

- ZIP extraction now validates archive entry names before creating or writing files and rejects absolute paths, traversal segments, backslashes, null bytes, and prefix collisions.
- The updater now requires a `.sha256` release asset and validates the NRO in streaming mode before atomic replacement.
- Duplicate legacy implementations in `source/` and `gui/source/` were removed.
- Format-truncation issues in production C++ were replaced with bounded-safe string construction.

## Quality Gate Status

- Stage 1 strict C++ syntax: passed.
- Integration/Pytest: 17 passed, 1 skipped.
- Stage 2 Catch2 unit suite: currently blocked on Linux by `-Werror=unused-result` in `tests/unit/test_zip_slip.cpp:140`.
- Switch `.nro` build and release workflow: passed for commit `1c7edcb`.

The QA gate should not be considered fully green until the Catch2 unit suite compiles and passes.
