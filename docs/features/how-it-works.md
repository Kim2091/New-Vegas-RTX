# How it works

New Vegas RTX has two parts that run inside the game:

- **The wrapper** (`d3d9.dll`), which decides, draw by draw, what RTX Remix
  receives.
- **The engine monitor** (`fnv_remix_nvse.dll`), an xNVSE plugin that tells
  the wrapper what the engine is doing.

<!-- include: README.md | How it works -->

The developer pages go deeper: [traced draws and the Remix
API](../fnv-api-only.md), [draw classification](../engine-classification.md)
and [hook compatibility](../hook-compat.md).
