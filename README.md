# sixel-desktop

Open a Linux desktop over SSH. If you have an SSH login and an X11 window
manager on the remote machine, you can run graphical applications from your
own computer. The screen, keyboard and mouse all use the same SSH connection.
SSH is the only service you need to expose. There’s no separate remote
desktop server to configure or extra port to open.

The app starts a fresh desktop for your account. It brings its own X server,
Xsixel, uploads it to your home directory and runs it for the session.
Choose applications from your window manager’s menu. Logging out of the
window manager or closing the connection ends that desktop.

## Get the app

Choose a package for the computer you’re connecting **from** on the
[releases page](https://github.com/dyne/sixel-desktop/releases/latest).

| Your computer | How to start |
| --- | --- |
| Windows x64 | Run the Setup installer, then open the app from the Start menu. Setup installs for your account. |
| macOS 15 or later | Download the Apple Silicon (`arm64`) or Intel (`x86_64`) zip, unzip it and move the app to Applications. The app is ad-hoc signed and has no Apple notarization. |
| Linux | For a remote desktop, [build with Xsixel](docs/linux-desktop.md#build-with-xsixel). The [prebuilt x86-64 archive](docs/linux-delivery.md) supports SSH terminal sessions and local replay. |

The Windows and macOS packages include Xsixel for both x86-64 and AArch64
Linux hosts. Choose the app for your own computer. It selects the matching
Xsixel when you connect.

## Connect to your first desktop

1. **Check the remote machine.** You need an SSH account and an installed X11
   window manager. Window Maker (`wmaker`) is the default. Openbox also works
   as a foreground window manager. On a minimal Linux install, check for
   `scp`, `xauth`, `xkbcomp`, XKB keyboard data and the X11 `fixed` font.
   [Remote host requirements](docs/ssh.md#embedded-xsixel)
2. **Have your SSH keys ready.** The app reads a private key file for your
   account and looks up the server’s verified host key in your OpenSSH
   `known_hosts` file. An unencrypted OpenSSH Ed25519 key is supported.
   [SSH key and host setup](docs/ssh.md#ssh-keys-and-host-verification)
3. **Open the app and connect.** Enter the host, user and SSH port. Check the
   paths to your private key and `known_hosts`. Select **Start an Xsixel X11
   session**. Leave **Window manager** blank for Window Maker, or enter the
   executable name, such as `openbox`. Click **Connect**.

From the command line, the same desktop session looks like this:

```sh
sixel-desktop alice@workstation --identity "$HOME/.ssh/id_ed25519" \
  --known-hosts "$HOME/.ssh/known_hosts" --xsixel
```

Add `--port 2222` if your host uses a different SSH port, or
`--window-manager openbox` to choose another window manager.

## How the desktop reaches you

Xsixel draws the remote X11 applications into the SSH terminal session and
sends the image to your computer. An ordinary SIXEL terminal can display
standard SIXEL updates. With sixel-desktop, Xsixel automatically negotiates
SIXEL+ for lossless 24-bit colour, scroll updates, local pointer drawing and
live desktop resizing. Frame acknowledgements let it adjust the update rate
to the connection. [SIXEL+ protocol details](docs/vt-host.md#sixel)

You can also turn off **Start an Xsixel X11 session** for a shell, run one
remote command, or replay a recorded terminal session locally. [SSH guide](docs/ssh.md) · [Local replay and source builds](docs/linux-desktop.md)

## For developers

[Build from source](docs/build.md) on Linux, macOS or Windows.
The [decoder reference](docs/decoder-provenance.md) describes the standalone
C library. The [VT host reference](docs/vt-host.md) covers text, graphics and
input. For the test fixtures and live desktop checks, see [reference
captures](docs/reference-capture.md) and [Linux integration tests](docs/linux-workflow.md).

sixel-desktop is free software under the [GNU GPL version 3 or later](LICENSE)
(GPLv3+). See [COPYING](COPYING) for the full license text.
