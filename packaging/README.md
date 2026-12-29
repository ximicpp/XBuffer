# Package manager recipes

The vcpkg port and the Conan recipe, kept here so that they can be updated and tested before they go to the public registries.
Both package the headers from GitHub's archive of the release tag, with the targets of the library's own CMake package. The version
and the checksums in them are those of the last release.

- `vcpkg/ports/xbuffer/`: for [microsoft/vcpkg](https://github.com/microsoft/vcpkg).
- `conan/`: for [conan-io/conan-center-index](https://github.com/conan-io/conan-center-index). `all/test_package/` is a program
  that uses the installed package; both checks below build and run it.

Both leave out x86 Linux and x86 Android, whose standard settings lack
[`-malign-double`](../docs/BUILD.md#32-bit-hosts), and FreeBSD and OpenBSD, where the tests have not run. A program on a big-endian
host links `XBuffer::big_endian`.

## Check locally

vcpkg, from a clone of microsoft/vcpkg (`./bootstrap-vcpkg.sh` once):

```sh
./vcpkg install xbuffer --overlay-ports=<XBuffer checkout>/packaging/vcpkg/ports
cmake -S <XBuffer checkout>/packaging/conan/all/test_package -B build/consumer \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/scripts/buildsystems/vcpkg.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/consumer && build/consumer/test_package   # prints "XBuffer X.Y.Z package: OK"
```

Conan 2:

```sh
conan create packaging/conan/all --version X.Y.Z -s compiler.cppstd=20
```

## After a release

1. Download `https://github.com/ximicpp/XBuffer/archive/refs/tags/vX.Y.Z.tar.gz` and take its `sha512sum` and `sha256sum`.
2. Set `version` in `vcpkg.json` and `SHA512` in `portfile.cmake`; set the version, `url` and `sha256` in `config.yml` and
   `conandata.yml`. Run both checks.
3. To publish, copy `vcpkg/ports/xbuffer/` to `ports/xbuffer/` in a fork of microsoft/vcpkg, run
   `./vcpkg format-manifest ports/xbuffer/vcpkg.json` and `./vcpkg x-add-version xbuffer`, and open the pull request; copy
   `conan/` to `recipes/xbuffer/` in a fork of conan-center-index.
