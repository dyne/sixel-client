# Xsixel

The backend comes from [the Xsixel branch of XLibre](https://github.com/jaromil/xlibre/tree/af84e1d43/hw/xsixel).
The input and output setup are derived from Xvfb. The signatures in
`InitOutput.c` and the Meson library names match the stable XLibre release
pinned in [xsixel-sources.txt](../../tools/xsixel-sources.txt). Both cell and
pixel SGR mouse reports use Xsixel's parser to preserve button releases
with the SDK's ncurses.

The sixel-desktop build downloads the pinned XLibre source and adds this
directory as a Meson target in a temporary build tree. See
[Building Xsixel](../../docs/ssh.md#building-xsixel) for the dyne/musl toolchain
and build commands.
