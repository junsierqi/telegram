# Repository instructions

- Follow [the project code style](docs/development/code-style.md) for new and modified code. Use the same naming, formatting and error-handling conventions across sessions.
- Preserve the established public interfaces, protocol field names and framework conventions. Keep style changes scoped to the implementation being changed.
- Keep `client_core` independent of Qt and platform UI. Keep account permissions and durable service data under the Python service.
