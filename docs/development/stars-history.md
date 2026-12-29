# Stars history and receipts

The native Stars page reads the authenticated account's existing transaction history through the Qt-free Core and Python service. History filters, pagination and receipt actions use real API responses. Accounts without stored history receive an empty collection. Existing preview data remains available only through the preview backend.

## Authority and durable records

`StarsHistoryService` projects `account_features[user_id]["stars_history"]`, containing a positive `revision` and an `entries` list. Existing JSON, SQLite and PostgreSQL persistence owns these records. Reading history or a receipt does not modify records, balances or entitlements. The existing authenticated dispatcher supplies the owner; neither request accepts an owner override. An unknown receipt returns a null entry and reveals no other account's data.

This slice provides no transaction ingestion, purchase, credit, transfer, withdrawal or Wallet operations. Payment provider, product and pricing decisions remain pending. Nonempty records installed by the validation scripts are explicit owned fixtures and do not demonstrate a real payment.

## Protocol and paging

`stars_history_request` accepts `filter` (`all`, `incoming` or `outgoing`), `cursor` and `limit` (1 through 100; default 50). Its response includes `user_id`, `account_scope`, `revision`, `filter`, `entries`, `next_cursor`, `all_loaded`, `has_incoming` and `has_outgoing`. Records sort by descending creation time and ID. A cursor binds the owner, service instance, revision, filter and offset. A different account, filter, revised snapshot or restarted service requires reloading. The cursor is a public paging position; session authorization is still required.

`stars_receipt_request` accepts an `id`. Its response includes the owner, account scope, revision, requested ID and an entry or null. Invalid requests use the existing structured errors; malformed stored records produce `stars_history_unavailable`, and stale paging positions produce `stars_history_cursor_expired`.

Amounts use signed 64-bit `whole` and `nano` from 0 through 999999999, following the existing floor convention. This new wire path encodes `whole` as a canonical decimal string because the portable JSON tree represents numeric values as doubles. No floating point conversion is used for the whole amount. Dates are integer milliseconds bounded by 253402300799999; revisions are integers from 1 through 9007199254740991. The service and Core reject malformed types, inconsistent directions, duplicate IDs and invalid response bindings. Receipt destinations must be HTTPS without embedded credentials.

## Native lifecycle

`client_core` exposes standard C++ DTOs and backend operations without Qt. The desktop adapter maps these into the established page models. The real backend advertises the history capability; preview backends keep the existing synchronous preview path.

Real history and receipt reads run outside the GUI thread. Completion checks retain the originating account, provider, page and modal lifetime. Closing the page or retiring its account discards late replies. Each filter retains its own snapshot and cursor. Receipt copy and link actions reload the receipt asynchronously and require the displayed owner, scope, revision and entry to remain current before performing the action. The exact signed 64-bit amount remains visible within the existing receipt layout.

## Verification

Run the service check independently of a desktop build:

```powershell
python scripts/validate_stars_history.py
```

Append `--binary <stars_history_test.exe>` (also accepted as `--sdk-exe`) to exercise the actual Qt-free SDK over TCP. The script checks JSON and SQLite durability, ownership, pagination, exact amounts, malformed data and replies, stale cursors and read-only behavior. `--postgres-dsn-file <owned-dsn-file>` additionally checks an explicitly supplied private PostgreSQL database. Never print or commit that file.

Run the actual native check with the separately built Qt 6.11.3 application:

```powershell
python scripts/validate_desktop_stars_history.py --binary <app_desktop.exe> --qt-bin <Qt-bin> --evidence-dir <new-directory> --theme light
```

Repeat with a separate evidence directory and `--theme dark`. The native assertions exercise real owner reads, all three filters, multiple pages, exact receipt amounts, fresh copy and URL actions, stale receipt rejection, delayed GUI responsiveness, account retirement and durable reload. URL dispatch is intercepted by the explicit test fixture. Evidence includes original application output and page captures. These offscreen, child-process 96 DPI checks do not establish physical desktop scaling, installed-package parity, payment processing or completion of either development stage.

The validator sweep runs the service check even when no SDK binary exists, and includes the SDK when it is present. Native validation requires its application and Qt runtime. Affected original workflows and the overall regression remain separate acceptance checks.
