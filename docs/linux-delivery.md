# sixel-term Linux x86-64 bundle

Extract the archive and run `sixel-term-linux-x86_64/bin/sixel-term`. Keep its
`bin`, `libexec`, `lib`, `share` and `notices` directories together. The launcher
locates its own directory; it does not depend on a developer SDK or current
working directory. For example:

```sh
./sixel-term-linux-x86_64/bin/sixel-term alice@server.example \
  --identity /absolute/path/id_ed25519 --known-hosts /absolute/path/known_hosts \
  --compress
./sixel-term-linux-x86_64/bin/sixel-term --replay /absolute/path/host.bin
```

The verified baseline is Debian 13, Linux x86-64 with glibc 2.41 and a working
X11 desktop. SDL3 3.2.10, SDL3_ttf 3.2.2 and libssh2 1.11.1 are included, as
are DejaVu Sans Mono and notices. `runtime-dependencies.json` lists every
remaining system SONAME and the exact Debian package/version used for
verification. These include FreeType, HarfBuzz, OpenSSL, zlib, graphics/audio
and desktop integration libraries used by Debian's SDL build. The system ELF
loader is `/lib64/ld-linux-x86-64.so.2`. This archive does not bundle glibc or
claim compatibility with older distributions. Use the manifest to provision
the documented baseline through the destination system's package manager.

Check the archive against the adjacent `.sha256` file. `SHA256SUMS` inside
the extracted directory covers its payload and notices. The client bundle
contains no identity files, host enrollment, user configuration, remote
producers or test server. See [SSH setup](ssh.md) for explicit key enrollment and launch.
The remote Linux host supplies si or Xsixel/Window Maker and its own runtime
dependencies. A local X11 session is needed to display the SDL window.

The source build uses a C11 compiler, CMake >= 3.20, SDL3 >= 3.2, SDL3_ttf
>= 3.2 and libssh2 development packages:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
python3 tools/package_linux.py --build build --sdk /absolute/runtime-sdk \
  --work /absolute/fresh-assembly --output /absolute/delivery
```

The SDK argument identifies the extracted Debian SDL runtime packages and
their copyright notices; installed system libssh2 supplies its notice. No
package is installed globally by the assembly script. Use ccache through
`-DCMAKE_C_COMPILER_LAUNCHER=ccache` when available, with a writable cache.
The assembly records the selected runtime dependencies and hashes. Test the
fresh archive extraction with an empty `LD_LIBRARY_PATH`, then rerun the live
acceptance harness using its launcher to establish installed delivery.
