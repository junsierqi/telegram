# Native desktop scale acceptance

The channel creation smoke test checks the requested Qt scale multiplier on the
actual host window. On the Windows native platform, that multiplier combines
with the window's native DPI. A primary screen or process DPI reading does not
identify the native DPI of a window on another monitor.

The smoke test reads the owned window through `GetDpiForWindow`, divides its DPI
by 96, and checks the original strict equality against that native base times
the requested multiplier. It does not change system DPI, monitor configuration,
or application scaling policy. Missing window DPI is a failure. Offscreen and
non-Windows paths retain their existing base of one.

Run the original channel lifecycle with light and dark themes at requested
multipliers one and two. Retain raw frames, native base, actual ratio and
expected ratio. A separate owned fixture must request a different multiplier
from the child environment and still fail the original scale assertion. Passing
offscreen checks does not establish native window or hardware acceptance.

The API's awareness-dependent behavior is documented in
[Microsoft's GetDpiForWindow reference](https://learn.microsoft.com/en-us/windows/desktop/api/winuser/nf-winuser-getdpiforwindow).

## Isolated full regression inputs

A copied source directory needs its own Git object store, index and HEAD for
validators that inspect tracked files. Bind those to the exact candidate tree;
do not redirect Git commands to the user's working tree through global Git
environment variables. Create the copy's `artifacts` output parent before
validators that create temporary output beneath it.

Business catalog and business hours checks accept an existing pinned renderer
and renderer repository. The sweep exposes optional `--asset-renderer` and
`--asset-renderer-repo` arguments and forwards them only to those consumers as
`--renderer` and `--renderer-repo`. Omitting either option preserves its existing
default behavior. Record the reference revision, renderer bytes and renderer
repository revision with the regression evidence. These inputs are validation
prerequisites, not a reason to move, delete or rebuild the user's existing cache.

Collect failed runs before changing their bound sources. A corrected run must
use fresh evidence directories, exact source bindings and a newly rebuilt
native executable when smoke C++ changes. Keep skipped provider, platform,
hardware and payment acceptance explicit; skips do not count as passes.
