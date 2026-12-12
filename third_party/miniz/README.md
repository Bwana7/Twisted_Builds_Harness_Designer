# miniz 3.0.2 (vendored)

Zip reader/writer for `.tbh` files. Copied here so building the app needs no
network access; upstream's CMake downloaded the same release at configure time.

- Source: https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip
- Archive SHA-256: `ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5`
  (the same value upstream pinned in `CMakeLists.txt`; checked before copying)
- Files taken from the archive unchanged: `miniz.c`, `miniz.h`, `LICENSE` (MIT).
  The examples, ChangeLog and readme were left out.

| File | SHA-256 |
|---|---|
| miniz.c | `0fcdc9888cb3a29ca8f176bac087e5fe6c7258a6ab06b1c271c1e109a11d3740` |
| miniz.h | `295d1a0041aea09609598c0f1f35c1977ca05ad662acbadcfdaac44c140af37b` |
| LICENSE | `0115478d567121238cf6cc1c0c361926cf07a49d9e4c9e66da97fac6a01646b3` |

Check the copy: `sha256sum -c third_party/miniz/SHA256SUMS` from the repository root.

To update: download the new release zip, check its SHA-256 against the release page,
copy the three files over, regenerate `SHA256SUMS`, and update this file.
