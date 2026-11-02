# Denbar SYSTEM ZIP Tools Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task.

**Goal:** Ship guarded, repeatable Manual/LocalSystem install/start/stop/status/recovery with the Windows ZIP.

**Architecture:** PowerShell 5.1-compatible operations over the existing service wrapper, a protected machine ledger and journal, immutable package inventory, and root CMD entry points. Separate deterministic planning/file transaction functions from Windows mutations for isolated tests.

**Tech Stack:** Windows PowerShell 5.1/7, CMD, CMake/CPack, existing UCRT64 build.

**Spec:** docs/superpowers/specs/2026-11-02-denbar-service-package-design.md

## Global Constraints

- Keep the current live SunshineService and RK3576 stream running during development and tests.
- Preserve all configuration/certificate/pairing data, including hidden files and interrupted transaction metadata.
- No unfamiliar service takeover, software encoder claim, driver installation or performance qualification.
- ASCII executable scripts, Chinese documentation, explicit host module selection, no target Python/Node dependency.

## Review Focus

- Unknown service, process, port ownership and missing/unsafe machine ledger must fail before changes.
- Same-length payload corruption, configuration external paths and reparse/overlapping paths must fail closed.
- Stop/copy/start/readiness failure and journal recovery must retain the only usable configuration.
- Private config must never be briefly copied under public read ACLs; parent deletion/replacement rights matter.
- UAC/path quoting and error codes must work in 5.1 as well as 7, with no hidden interactive test waits.

### Task 1: File contracts and service transaction engine

**Files:** tools/denbar/service-core.ps1, tools/denbar/service.ps1, tools/denbar/service-runtime.ps1, tests/denbar/service.Tests.ps1.

- [x] Write failing self-contained tests for package inventory, path/config guards, planning, idempotence and foreign ownership.
- [x] Implement the guarded plan, real file backup/copy, managed ledger/journal and injected operation transaction.
- [x] Add failure/recovery/concurrency tests and run both PowerShell hosts.

### Task 2: Windows integration and entry points

**Files:** tools/denbar/service-runtime.ps1, scripts/denbar/*.cmd, tests/denbar/service.Tests.ps1.

- [x] Add failing tests for dispatch/elevation argument integrity, exit propagation and readiness failures.
- [x] Implement elevation staging, protected ACLs, SCM/firewall ownership, token/session/port readiness and existing shortcut compatibility.
- [x] Add root launchers; run all isolated tests without touching the real service.

### Task 3: Package, docs and final review

**Files:** cmake/packaging/windows.cmake, cmake/packaging/denbar_manifest.cmake.in, docs/denbar/windows-service.md, docs/denbar/phase1-progress.md.

- [x] Add install rules and complete package inventory generation.
- [x] Build/package using the pinned workflow and inspect ZIP contents/manifest/config exclusion.
- [x] Document fresh install/import/managed upgrade/start/stop/status/recovery and remaining real RTX tests.
- [x] Independent fresh review; fix concrete findings, rerun affected tests, commit locally and report the actual artifact.

Verified release artifact: `denbar-stream-3e2d027a-win64-dev.zip`, clean runtime/source commit
`3e2d027a643eb0ad4d74537849c687a62c88bdc4`, 158 inventoried payload files, 173 ZIP entries.
SHA-256: `4983956d5c78b97918a7381c854abe9709f445c9012a55ee87ed227ceee3708c`.
Both PowerShell hosts pass 65 isolated checks; existing inventory 16 and backup ACL 3 pass.
Strict docs build passed (1188 pages before this final result entry). Native install/upgrade/UAC on another RTX host remains pending.
