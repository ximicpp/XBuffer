# Package manager recipes

Recipes that install XBuffer through vcpkg and Conan, kept here so each release can update and test
them before they go to the public registries. Both package the C++20 field-list path, which needs
only the standard library; a consumer may compile as C++20, C++23 or C++26. The C++26 reflection path
(P2996 compilers plus pinned Boost and TypeLayout headers) is not packaged. Both download the release
source archive `xbuffer-<VERSION>.tar.gz` from the GitHub release page.

The vcpkg port has one optional feature, `big-endian` (off by default): `xbuffer[big-endian]` builds
the package with `XBUFFER_PORTABLE=ON`, so `XBuffer::xbuffer` carries `XBUFFER_PORTABLE=1`, and
installs `contrib/portable/xbuffer_portable.hpp` as `include/xbuffer_portable.hpp`
([contrib/portable](../contrib/portable/README.md)). It changes nothing on a little-endian triplet; a
big-endian triplet needs it (without it the port stops at the library's endianness check). The port
leaves out x86 Linux and x86 Android, whose stock triplets lack `-malign-double`; a custom triplet
with the flags is in [BUILD_AND_PLATFORMS.md](../docs/BUILD_AND_PLATFORMS.md#32-bit-hosts). It also
leaves out OpenBSD, where the library is compiled but its tests have not run; FreeBSD is in since 2.2.0.

| Directory | What | Registry it is written for |
| --- | --- | --- |
| `vcpkg/ports/xbuffer/` | `vcpkg.json`, `portfile.cmake`, `usage` | [microsoft/vcpkg](https://github.com/microsoft/vcpkg) |
| `conan/` | `config.yml`, `all/conanfile.py`, `all/conandata.yml`, `all/test_package/` | [conan-io/conan-center-index](https://github.com/conan-io/conan-center-index) |
| `test_consumer/` | A CMake project that finds the installed package and runs a round trip (with fixed-size messages from 2.2.0 on) | Used by the checks below |

## Check locally

vcpkg, from a clone of microsoft/vcpkg (`./bootstrap-vcpkg.sh` once):

```sh
./vcpkg install xbuffer --overlay-ports=<XBuffer checkout>/packaging/vcpkg/ports
cmake -S <XBuffer checkout>/packaging/test_consumer -B build/consumer \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/scripts/buildsystems/vcpkg.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/consumer && build/consumer/xbuffer_test_consumer   # prints "... package: OK"
```

The same with `xbuffer[big-endian]`: the consumer also sends the wire through `xbuffer_portable.hpp`
and prints `contrib/portable: XBUFFER_PORTABLE=1` first. On a big-endian triplet (for example
`s390x-linux` with a cross toolchain chainloaded, run under `qemu-s390x`) that is the real conversion.

Conan 2 (builds and runs `all/test_package`):

```sh
conan create packaging/conan/all --version X.Y.Z -s compiler.cppstd=20
```

## Each release

1. After the release assets are uploaded, download `xbuffer-X.Y.Z.tar.gz` and take its hashes:
   `sha512sum` for vcpkg, `sha256sum` for Conan.
2. vcpkg: set `version` in `vcpkg.json` and `SHA512` in `portfile.cmake`.
3. Conan: add the version to `config.yml` and its `url` and `sha256` to `all/conandata.yml`.
4. Run both checks above.

## Submitting to the public registries

These steps are done by the maintainer, from the maintainer's GitHub account.

**vcpkg** ([maintainer guide](https://learn.microsoft.com/vcpkg/contributing/maintainer-guide)):

1. Fork microsoft/vcpkg, copy `vcpkg/ports/xbuffer/` to `ports/xbuffer/`. The port was first
   proposed as `ximicpp-xbuffer`; the vcpkg reviewer found the project as the first web result for
   "xbuffer" and suggested the short name (microsoft/vcpkg#55653).
2. Run `./vcpkg format-manifest ports/xbuffer/vcpkg.json` and `./vcpkg x-add-version xbuffer`;
   commit both the port and the generated `versions/` files. When the registry has the new version,
   change the version that the README's "Use it" section names for vcpkg.
3. Open the pull request as a draft until its CI passes. The guide asks new ports for six months of
   releases or of public development; the repository has been public since 2024. Say in the pull
   request that the project took the name XBuffer in 2.0.0 and has kept it since, because the
   guide treats frequent renames as a sign of immaturity.

**ConanCenter**
([adding packages](https://github.com/conan-io/conan-center-index/blob/master/docs/adding_packages/README.md),
[inclusion criteria](https://github.com/conan-io/conan-center-index/blob/master/docs/adding_packages/inclusion_criteria_for_new_recipes.md)):

1. Fork conan-io/conan-center-index, copy `conan/` to `recipes/xbuffer/`, open the pull request and
   sign the CLA on the first one.
2. The inclusion criteria weigh adoption beyond the author (dependent projects, other package
   managers, outside issues, pull requests or stars), a stable name and release cadence, public CI,
   and human review of the code. Submit once some of these are visible, for example after the vcpkg
   port is merged and public CI runs; before that a proposal is likely to be asked to wait.
