# Native Kiln Recipe Demo

Use `tools/content_package.py build` on this directory for a desktop module or
add its source root to `MINECRAFTC_CONTENT_PACKAGES` for a compiled-in example.
The C code queries `minecraftc.recipes` v2 and uses its v1 table for crafting,
smelting and the item group. Both versions' recipe descriptors can refer to
the same group before the example registers it.

Use this package in a separate test profile from the
[data example](../recipe_demo/README.md). Both use the same package ID and
gameplay definitions, with distinct native and data compatibility requirements.
