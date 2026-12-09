## Requirements

### macOS >=26

```sh
xcode-select --install
brew install llvm lld cmake ninja

# apple's clang can't produce windows binaries so force to use the one from llvm.
export PATH="$(brew --prefix llvm)/bin:$PATH"
```

### Linux

Running Mime requires x86_64 Linux with KVM enabled and RW access to `/dev/kvm`.

#### Arch Linux

```sh
sudo pacman -Syu --needed base-devel clang llvm lld cmake ninja wayland libxkbcommon \
  libpipewire curl vulkan-icd-loader
```

#### Debian and Ubuntu

```sh
sudo apt install clang lld llvm cmake ninja-build pkg-config libwayland-dev \
  libwayland-bin libxkbcommon-dev libcurl4-openssl-dev libsystemd-dev \
  libpipewire-0.3-dev libvulkan1
```

#### Fedora

```sh
sudo dnf install clang lld llvm cmake ninja-build pkgconf-pkg-config wayland-devel \
  libxkbcommon-devel libcurl-devel systemd-devel pipewire-devel vulkan-loader
```

#### NixOS

```sh
nix develop
```

The shell has the toolchain and libraries, the build below works as is.

## Build

```sh
cmake -B build -G Ninja
cmake --build build
```

On Linux, this builds both `build/mime` and `build/mimed`.

## Run

On Linux, run `mimed` as a root service so `mime up` and `mime run` work without `sudo`.

```sh
sudo build/mimed
```

In another terminal, start the machine and run programs as your regular user.

```sh
build/mime up
build/mime run /path/to/program.exe
build/mime down
```

`mimed` runs as root to read `/sys/firmware` and PCI configuration, pass `/dev/tpmrm0`, provide the privileged port bind helper, and manage swap pagefiles. The machine and every Windows program always run as your regular user, and `mime up` always requires `mimed` to be running.

To install `mime`, `mimed`, `mimed.service`, the icon, and the Open With desktop entry from a local build, use CMake install and enable the service.

```sh
sudo cmake --install build --prefix /usr/local
sudo systemctl daemon-reload
sudo systemctl enable --now mimed.service
```

## Packaging

To build `.deb`, `.rpm`, and Arch Linux packages locally with [nfpm](https://nfpm.goreleaser.com), configure with `-DCMAKE_INSTALL_PREFIX=/usr` and run:

```sh
MIME_VERSION=0.2.0 nfpm package -f packaging/nfpm.yaml -p deb
MIME_VERSION=0.2.0 nfpm package -f packaging/nfpm.yaml -p rpm
MIME_VERSION=0.2.0 nfpm package -f packaging/nfpm.yaml -p archlinux
```

## Issues or PRs

If you're on GitHub, you should use [code.vexcited.com](https://code.vexcited.com/mime/mime/issues) instead. GitHub is a read-only mirror.

## Commits

You should absolutely follow [Conventional Commits](https://www.conventionalcommits.org).
