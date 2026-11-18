# Idea

- Title: Desktop disconnected action review
- Slug: desktop-offline-review
- Created At (UTC): 2026-11-14T08:19:16+00:00

## Original Idea



Continue the authorized review and repair of existing uncommitted desktop actions. Related Session: 20260515-0425-desktop-ui-tool-mouse-response-parity.
## Requirements





- Target outcome: Honest disconnected UI actions and preserved cached browsing.
- Primary user: Desktop client users reconnecting or viewing cached chats.
- Main flow: No client -> connect-first message without mutation; connected -> existing typed RPC; cached media -> local list.
- Success criteria: Build, store tests, static contracts, network smoke and GUI smoke pass.
- Non-goals: Offline queue, backend changes, screenshot recalibration and release operations.
- Constraints: Preserve unrelated user changes.
- Unknowns: Existing GUI image drift is non-blocking and must be disclosed.

## Intake Gate

- Understanding: Review and repair existing desktop changes, preventing disconnected operations from pretending to succeed on the server.
- Assumptions: User continuation authorizes reversible fixes and local validation. Offline mutations have no replay queue. Existing connected RPC behavior must remain.
- Acceptance Criteria: Disconnected report, account features, emoji status, stories, gifts, leave, mute and flags do not write fake settings or unsynchronized state. Cached media remains viewable. Build and targeted validators pass against the exact rebuilt binary.
- Need Confirmation: no
- Confirmation Reason: Narrow reversible repair within the explicitly continued review scope.

## Controlled Exploration

- Exploration Needed: no
- Exploration Mode: no-fork
- Trigger: Concrete defect confirmed in the existing uncommitted diff.
- Constraints: Preserve connected RPC contracts and unrelated changes; no commit, push or deployment.
- Planned Scope:
  - Required Now: TASK-1 and REQ-1; main.cpp and client architecture note.
  - Deferred: Original screenshot parity, external providers, signing and other backlog work.
  - What READY Will Cover: Remove fake server success and retain read-only media fallback; validate build and runtime.
- Decision:
  - Chosen option: Use existing connect-first guards for server mutations and retain cached read-only media.
  - Decision reason: No offline queue exists; QSettings mock values cannot fulfill server-side operations.
  - Rejected options: Preserve fake success; add an offline replay queue (changes persistence/protocol scope).
  - Unverified items: Exact screenshot parity and live production integration.
  - Decision adequacy: Existing connected paths remain intact; no architecture expansion required.

## Code-grounded Planning

- Read callers: right-panel leave/report handlers, drawer account actions, emoji/story/gift methods, notification toggle, conversation flag mutation and shared-media paging in main.cpp.
- Writes: existing diff writes mock/* into QSettings and local flags into DesktopChatStore with save_cache, with no synchronization replay.
- Existing pattern: HEAD guards server mutations when client_ is null; connected paths await typed RPC responses before success.
- Self-challenge: Cache-only shared media is useful and should remain. Local pin/archive/mute without replay can diverge from authoritative server state. Archiving is not leaving a group. Default zero balances are not account data.
- Workflow observation: Quickstart refused runtime evidence, requiring structured tracking for this narrow review. Record as workflow cost; do not modify the skill.

## Task Classification

- File changes: yes
- Semantic impact: yes
- Tracking required: yes
- Reason: Existing uncommitted UI behavior needs a bounded repair with runtime verification.

## Acceptance Matrix

| ID | User Goal Fit | Acceptance Examples | Counterexamples | Non-Goal Boundaries | Expected Path | Negative/Invalid Inputs | Boundary Cases | State/Persistence | Rollback/Cancellation | Error Reporting | Observability | Real Product Path | Validation Type |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| REQ-1 | Finish desktop review | No fake success without client; cached media visible | Local archive reported as leave | No offline replay or providers | Guard then RPC; read cached media | Empty conversation returns | No connection; empty media | No mock settings or local mutation for server operations | Dialog cancellation preserves state | Connect-first status; RPC errors unchanged | Status messages and validator output | Desktop build, network smoke, GUI smoke | real-product-path |
## Design



- Restore existing guards for server-only operations; preserve all connected RPC bodies.
- Keep load_shared_media_page_from_store for cached read-only content and label its result as cached.
- Document disconnected action semantics in client.md. No new module or protocol.
## Implementation Plan



Gate Status: READY

### TASK-1: Repair and verify disconnected desktop actions

Status: pending

Files:
- client/src/app_desktop/main.cpp
- docs/architecture/client.md

Execution Details:
- Remove mock QSettings successes for report/account/emoji/story/gift.
- Restore connect-first guards for leave and server-owned flags/mute; keep cache unchanged on refusal.
- Preserve cached media fallback and describe cached results accurately.
- Update client architecture note; build exact target and run existing relevant validators.

Implementation Quality Contract:
- Existing Pattern Evidence: Source file client/src/app_desktop/main.cpp diff against HEAD guards server actions when client_ is null and only reports success after typed RPC completion.
- Assumption Handling: Source inspection evidence shows no offline replay queue; verify by command rg and keep unsupported runtime behavior unverified.
- Scope Boundary: TASK-1 REQ-1 file scope is client/src/app_desktop/main.cpp and docs/architecture/client.md; reject unrelated edits.
- Real Path / Mock Policy: real-product-path validation uses the compiled binary; source-only evidence supports guards. Connected server RPCs stay real; cached media is read-only, no mock mutation.
- Regression Surface: command python scripts/validate_desktop_right_panel.py and desktop network smoke test; store test and GUI media rendering.
- Security/Safety Notes: Do not claim moderation or membership effects absent server acknowledgment.
- Shortcut Risk Check: Static token checks alone do not prove GUI behavior; build and runtime smoke supplement source review.
- Reviewer Must Verify: Review quality contract and acceptance counterexamples, check obvious better alternative to rollback all useful cache code, and verify Original connected branches survive; no mock writes remain; cache browsing remains; validate exact rebuilt binary rather than stale preferred build folders.

Done Criteria:
- All reviewed offline mutations return connection guidance without fake persistence.
- Cached media fallback remains and explicitly reports cache provenance.
- Matching client documentation updated; build, store and relevant validators pass.

Planned Verification:
- source-only: button responses, parity functions, account wiring, right-panel and related desktop validators.
- manual-inspection: compare original diff and repaired branches; confirm no mock writes.
- real-product-path: cmake build-codex-verify app_desktop and app_desktop_store_test; store test binary; network and GUI smoke with candidate selection overridden to the exact build-codex-verify binary.
