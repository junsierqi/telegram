# Desktop artwork build tools

Each directory contains the original exporter and its CMake recipe. These are
development inputs, not application resources. Build outside this source tree
and supply the recipe's pinned rlottie source or library location explicitly.
The renderers, recipes and generated artwork retain their original bytes and
source/license records. The runtime does not depend on these exporter binaries.

The import commands remain under `scripts/import_desktop_*.py`.
`scripts/desktop_asset_paths.py` resolves their stable logical catalog names
(such as `contact/tools/export.cpp`) to these physical source locations.
Catalog counts and source hashes include reproducibility inputs; they are not
counts of files embedded in the application. Importers read and write source
inputs at the new locations, while images and animation atlases retain their
existing resource paths. Do not copy the exporters back into runtime assets.

`native_contact` expects the pinned renderer cloned into its `source` child,
as declared by its unchanged recipe. Other recipes accept their documented
`RLOTTIE_ROOT` or `RLOTTIE_SOURCE_DIR`. Keep build outputs in an ignored build
or artifacts directory. Pinned renderer dependencies are obtained separately;
their absence does not authorize substituting artwork or changing frame hashes.
