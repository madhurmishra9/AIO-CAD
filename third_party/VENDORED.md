# Vendored sources

Small third-party sources committed to the repository, unmodified. Licences are in each folder and in `LICENSES.md`.

| Folder | Upstream | Version | Download | SHA-256 of the download |
|---|---|---|---|---|
| `nlohmann_json/` | https://github.com/nlohmann/json | 3.12.0 | `releases/download/v3.12.0/json.hpp` (+ `LICENSE.MIT` from the tag) | `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63` |
| `clipper2/` | https://github.com/AngusJohnson/Clipper2 | 2.0.1 | `git` tag `Clipper2_2.0.1` (commit `21ebba05db8894f0c7217ad35ea518080f324946`): `CPP/Clipper2Lib/{include,src}` and `LICENSE` | tree `86a41327566bce8ca4a7431455c8f2614a505348feefeb0c6221291ed36803ec` (`sha256sum` of every file, sorted by path, run in `clipper2/`) |
| `earcut/` | https://github.com/mapbox/earcut.hpp | 3.2.5 | `git` tag `v3.2.5` (commit `90269656e5fddf8facd511d8bd6e77cbf2e492e7`): `include/mapbox/earcut.hpp` and `LICENSE` | tree `b8703cc8323f7c3c6c06af95387a59073fde5542adecb93c3434f94ad7cc08bf` |
| `core/src/draw2d/hatch_patterns.inc` (generated) | https://github.com/LibreCAD/LibreCAD | `947d616` (`LIBDXFRW_LIBRECAD_COMMIT`) | `librecad/support/patterns/*.dxf` (18 tiles), converted by `tools/gen_hatch_patterns.py <checkout>` | tiles `f46602694c188aa7761d88d994bdaf51f8ad30a28be2b06a8ead58038d537fcf` (`sha256sum` of the 18 files, sorted by name) |
| `miniz/` | https://github.com/richgel999/miniz | 3.0.2 | `releases/download/3.0.2/miniz-3.0.2.zip` (`miniz.c`, `miniz.h`, `LICENSE`) | `ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5` |
| `stb/` | https://github.com/nothings/stb | 2.28 as patched by Debian (upstream's own header has known, unfixed memory errors) | Ubuntu package `libstb-dev` `0.0~git20230129.5736b15+ds-1.2` (amd64): `usr/include/stb/stb_image.h`; `LICENSE` is the end of that file | package `6b1359d666fc9a48dfcdb8f3cc6f14c4e5dc6a8fea2d1cf0501e1a58046e1865`, header `38e08c1c5ab8869ae8d605ddaefa85ad3fea24a2964fd63a099c0c0f79c70bcc` |
| `fonts/noto/` | https://github.com/notofonts/notofonts.github.io | as of 2026-12-24 | `fonts/<Family>/unhinted/ttf/<Family>-Regular.ttf` (and `NotoSans-Bold.ttf`), and `OFL.txt` | `sha256sum *.ttf \| sort -k2 \| sha256sum`: `3fb2b0c502fd9f737bf08f325662bbea66d9fbb8a901e56fe9b48e7a98724ca7` |
