# Package manager recipes

Recipes that install XBuffer through vcpkg and Conan, kept here so each release can update and test
them before they go to the public registries. Both package the C++20 field-list path, which needs
only the standard library; a consumer may compile as C++20, C++23 or C++26. The C++26 reflection path
(P2996 compilers plus pinned Boost and TypeLayout headers) is not packaged. Both download the release
source archive `xbuffer-<VERSION>.tar.gz` from the GitHub release page.

| Directory | What | Registry it is written for |
| --- | --- | --- |
| `vcpkg/ports/ximicpp-xbuffer/` | `vcpkg.json`, `portfile.cmake`, `usage` | [microsoft/vcpkg](https://github.com/microsoft/vcpkg) |
| `conan/` | `config.yml`, `all/conanfile.py`, `all/conandata.yml`, `all/test_package/` | [conan-io/conan-center-index](https://github.com/conan-io/conan-center-index) |
| `test_consumer/` | A CMake project that finds the installed package and runs a round trip | Used by the checks below |

## Check locally

vcpkg, from a clone of microsoft/vcpkg (`./bootstrap-vcpkg.sh` once):

```sh
./vcpkg install ximicpp-xbuffer --overlay-ports=<XBuffer checkout>/packaging/vcpkg/ports
cmake -S <XBuffer checkout>/packaging/test_consumer -B build/consumer \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/scripts/buildsystems/vcpkg.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/consumer && build/consumer/xbuffer_test_consumer   # prints "... package: OK"
```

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

1. Fork microsoft/vcpkg, copy `vcpkg/ports/ximicpp-xbuffer/` to `ports/ximicpp-xbuffer/`. The port is
   named in the `Owner-Project` form the vcpkg guide accepts when a short name is not clearly the
   project's (other projects called xbuffer rank higher in web searches). The CMake package stays
   `XBuffer`.
2. Run `./vcpkg format-manifest ports/ximicpp-xbuffer/vcpkg.json` and `./vcpkg x-add-version ximicpp-xbuffer`;
   commit both the port and the generated `versions/` files.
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
