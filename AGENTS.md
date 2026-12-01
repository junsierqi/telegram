# Repository instructions

- Follow [the project code style](docs/development/code-style.md) for new and modified code. Use the same naming, formatting and error-handling conventions across sessions.
- Preserve the established public interfaces, protocol field names and framework conventions. Keep style changes scoped to the implementation being changed.
- Keep `client_core` independent of Qt and platform UI. Keep account permissions and durable service data under the Python service.
- Follow the agreed acceptance order: desktop functionality and full-page UI against Telegram Desktop 7.4.4 on Qt 6.11.3, Python service APIs/data/persistence/integration, Android and iOS with the shared service, then Wallet as stage four. Record service requirements during desktop work. Commit meaningful verified milestones and continue remaining authorized work.
- Develop desktop and Python service together by feature, through UI, shared core, API, durable data and real integration. The first two stages are acceptance checkpoints. Track preview-only flows explicitly. After service changes, verify affected workflows and rerender affected pages when their presentation changes, then run the final overall regression.
- When isolating a commit from existing work in progress, validate the commit candidate and the actual working tree separately. A passing isolated build does not prove that working-tree API or namespace changes are compatible. Preserve any verification program the user has left running; use a separate executable output directory for integration builds.
