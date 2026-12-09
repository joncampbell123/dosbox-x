---
name: github-pr-review
description: Fetches, filters, replies to, and resolves GitHub PR review threads using the GitHub CLI (gh) with JSON payloads passed as files, immune to Windows/PowerShell quoting issues. Use whenever triaging or resolving PR comments on GitHub.
---

# Skill: `github-pr-review`

## Purpose
Streamlines PR review triage and thread resolution via `gh api graphql` on Windows while avoiding:
- Truncated raw GraphQL dumps (filters unresolved threads and strips bot HTML/prompt boilerplate).
- Stale `GITHUB_TOKEN` environment variable overrides (runs an upfront `gh auth status` diagnostic).
- Quoting damage: every GraphQL payload goes to gh as a BOM-less UTF-8 file (`gh api graphql --input <file>`, in `scripts/gh-graphql.ps1`), so backticks, double quotes, non-ASCII text and Windows paths arrive verbatim.

Both scripts run under Windows PowerShell 5.1 (`powershell`) and PowerShell 7 (`pwsh`). Under 5.1, piping a payload to gh on stdin fails with `Problems parsing JSON (HTTP 400)`; that is why the payload is a file.

## Scripts

### 1. Fetch PR Review Threads
```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/github-pr-review/scripts/fetch-pr-threads.ps1 -Pr 3 -UnresolvedOnly
```
- Defaults to the `owner/name` of the `origin` remote, or specify `-Owner` and `-Repo`.
- Use `-UnresolvedOnly` to show only open threads and save context tokens.
- Strips CodeRabbit HTML `<picture>` badges and `<details>Prompt for AI Agents</details>` blocks for concise output.

### 2. Batch Reply & Resolve Threads
Create a UTF-8 JSON file (e.g., in your scratch directory) containing an array of objects:
```json
[
  {
    "threadId": "PRRT_...",
    "body": "Addressed in commit abc1234: ...",
    "resolve": true
  }
]
```
Then run:
```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/github-pr-review/scripts/resolve-pr-threads.ps1 -InputJson "path/to/actions.json"
```
- The keys are exactly `threadId` (required), `body` (the reply text) and `resolve` (boolean, default `true`). The whole file is checked first: an element that is not an object (`null`, a nested array), an entry with any other key (e.g. `"reply"`), without `threadId`, with a present key whose value has the wrong type (a quoted `resolve`, `"body": null`), or with no `body` and `"resolve": false` fails the run before any thread is touched. So does a file that is empty, not valid JSON, or not a top-level array. Keys are case-sensitive. A key repeated within one entry is not detected: the JSON parser keeps the last value, so write each key once.
- Set `"resolve": false` to reply without resolving.
- Omit `"body"` to resolve without posting a reply.

## Tests
Offline, against a fake `gh` (`tests/fake-gh/`). Run under both shells after changing a script:
```powershell
powershell -ExecutionPolicy Bypass -File .agents/skills/github-pr-review/tests/github-pr-review.Tests.ps1
pwsh -File .agents/skills/github-pr-review/tests/github-pr-review.Tests.ps1
```
