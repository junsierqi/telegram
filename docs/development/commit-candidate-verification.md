# Verifying an isolated commit candidate

An isolated directory must represent the full proposed commit. Copying only the
new feature over a previously successful directory can retain old tracked files,
including different client implementation and validation scripts. A passing GUI
suite in that directory does not establish compatibility with the current index.

1. Preserve the user's verification executable and running program. Build and run
   integration checks in separate output directories.
2. Stage only the intended milestone. Review `git diff --cached` and keep unrelated
   working-tree edits unstaged. The index is the proposed commit's source snapshot.
3. Export the complete index into an owned, isolated source directory. For a fresh
   directory, `git checkout-index --all --prefix=<absolute-directory>/` exports the
   snapshot without changing the working tree. Do not overlay only feature files
   on an old snapshot and assume its remaining files are current.
4. Run `python scripts/verify_commit_candidate.py --candidate-root <directory>`.
   It compares every indexed regular file using its Git object hash and reports
   missing/different files. It supports Git SHA-1 and SHA-256 object formats.
   Untracked runtime/build output is outside this check; prefer fresh source
   directories and explicit source lists rather than relying on leftover files.
5. Configure/build the isolated candidate and the actual working tree separately.
   Run affected protocol, storage, native integration and desktop workflow checks
   against the corresponding service sources and executable. A working-tree pass
   cannot substitute for candidate validation, or vice versa.
6. Run the source check again and `git diff --cached --check` before committing.
   Keep original failure evidence, rerun after correcting the actual cause, and
   record external acceptance separately. Do not describe a later pass as proof
   that an unrelated intermittent issue has been fixed.

Do not use `git -C <candidate> status` to identify the isolated revision unless
that directory is itself a repository. Git can walk up to the parent working
checkout and display its branch, even when candidate source files are stale.

`python scripts/validate_commit_candidate.py` checks source identity against an
owned temporary index: it detects missing files and byte/line-ending differences,
ignores unstaged source edits, and permits local untracked output. These are
verification-tool checks, not substitutes for a build or product regression.
