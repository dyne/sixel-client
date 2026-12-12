# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
xsixel_server = executable(
    'Xsixel',
    [
        'InitInput.c',
        'InitOutput.c',
        'sixel.c',
        'present.c',
        'rgb24.c',
        'pacing.c',
        '../../mi/miinitext.c',
        '../stubs/ddxBeforeReset.c',
    ],
    include_directories: inc,
    dependencies: [common_dep, dependency('libsixel', static: true), dependency('ncursesw', static: true), dependency('zlib')],
    link_with: [
        libxserver_miext_shadow,
        libxserver_main,
        libxserver_fb,
        libxserver,
        libxserver_xkb_stubs,
        libxserver_xi_stubs,
        libxserver_glx,
        libglxvnd,
    ],
    install: true,
)

install_man(configure_file(
    input: 'man/Xsixel.man',
    output: 'Xsixel.1',
    configuration: manpage_config,
))
