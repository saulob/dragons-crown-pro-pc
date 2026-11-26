# Launcher header art

`header-art-source.png` is the source of truth: an original digital painting of an antlered red dragon guarding its
treasure in an ancient dungeon, with golden energy lines for the online community. It is not official Dragon's Crown
artwork. 2172x724, kept byte for byte as approved. Do not edit it.

`header-art.png` is the runtime asset derived from it: 3840x432 RGBA (8.89:1). Do not edit it by hand. Regenerate it
from the repository root with FFmpeg on PATH; the output is deterministic:

```powershell
.\tools\make-header-art.ps1
```

The script crops the full-width band of rows 205-544 (antlers, head, claws, chest, treasure and energy lines), scales
it proportionally to 432 rows (2760 wide), pads the left with transparency to 3840, and applies two smoothstep alpha
masks: 0 up to 30% of the width rising to 1 at 50% (the padding ends at 28.1%, so the first painted column is
transparent), and a fade over the bottom 14% into the page.

The launcher draws the PNG over its header gradient at the header's full height, flush with its top, right and bottom,
and crops only the left in narrow windows (`launcher/header_art.h`). Do not draw it as one quad: SDL's software
renderer, which the launcher uses on Windows, drops triangles that big. Only `header-art.png` ships in packages;
`home_background.png` below is a separate image.

# Sponsor heart

`sponsor-heart.svg` is the source of truth for the heart in the Sponsor on GitHub buttons (CC0, see
`packaging/licenses/THIRD-PARTY-LICENSES.txt`). `sponsor-heart.png` is the runtime asset, a white 64x64 rendering of it
with a transparent background. Do not edit it by hand; regenerate it after every SVG change, from the repository root
with rsvg-convert (MSYS2 `mingw-w64-clang-x86_64-librsvg`):

```sh
rsvg-convert -w 64 -h 64 -f png -o assets/launcher/sponsor-heart.png assets/launcher/sponsor-heart.svg
```

The launcher draws it before the button label, as a square slightly taller than the label's text.

# Home background

`home_background.png` is the runtime artwork of the Home page, AI-generated for the Dragon's Crown Pro PC launcher
Home: ancient stone ruins, a river and waterfall under a golden sunset, and a fantasy kingdom on the right. It is not
official Dragon's Crown artwork. 1672x941, no source file. The launcher crops it to the Home panel anchored to the
right edge, darkens it and draws it nowhere else (`launcher/home_art.h`).

# Page icons

`icons/` holds the sidebar's thirteen SVGs and the three Editor button SVGs (`appearance.svg`, `inventory.svg`, `back.svg`), the source of truth, with no rendered copies. They are
compiled into the launcher (`launcher/page_icons.cpp`), so they ship in no package as loose files. `icons/SOURCES.md`
records where each one came from and its license.
