## Installation

Mime is at an early stage. Releases ship a binary for x86_64 Linux, on any other platform build from source, see [CONTRIBUTING.md](CONTRIBUTING.md).

Mime needs RW access to `/dev/kvm`, add your user to the `kvm` group if it is not world writable.

### Linux

```sh
curl -fsSL https://mime.vexcited.com/install.sh | sh
```

### NixOS

```nix
{
  inputs.mime.url = "git+https://code.vexcited.com/mime/mime.git";

  outputs = { nixpkgs, mime, ... }: {
    nixosConfigurations.<hostname> = nixpkgs.lib.nixosSystem {
      modules = [
        mime.nixosModules.default
        { programs.mime.enable = true; }
      ];
    };
  };
}
```

```sh
sudo nixos-rebuild switch
```

Move to a new release with `nix flake update mime`.

## Usage

On x86_64, Mime checks the CPU and all GPUs during setup and at each machine start.
It downloads missing files for the vendors present, including both GPUs on hybrid systems.
Mime keeps unused vendor files in its cache and hides them from Windows.

Setup downloads individual files when available and fetches only the required parts of the installation image for the rest.
It prints the paths to drive C and the download cache when it finishes.
To enable an optional feature later, replace `<name>` with a name from `mime features list`.

```sh
mime setup # first time setup, also happens on first "mime up"

mime up
mime status

mime run ~/program.exe
mime run --admin ~/setup.exe

mime apps
mime apps --installed
mime apps --scheme

mime uninstall <id>

mime features list
mime features enable <name>
mime features disable <name>

mime config
mime config set locale fr-FR

mime down
mime down --force
```

Every command is explained on [mime.vexcited.com/docs](https://mime.vexcited.com/docs/commands/).

## Configuration

Mime reads `$XDG_CONFIG_HOME/com.vexcited.mime/config.ini`, which defaults to `~/.config/com.vexcited.mime/config.ini`.
It is read when the machine starts, so run `mime down` after a change.

### Default Values

```ini
[desktop]
shortcuts = false
protocols = true
```

### Keys

| Section     | Key         | Type      | Default | Platform | Description |
| ----------- | ----------- | --------- | ------- | ------- | ----------- |
| `[desktop]` | `shortcuts` | `boolean` | `false` | Linux   | Exports the Start Menu and desktop shortcuts of Windows programs as `.desktop` entries in `$XDG_DATA_HOME/applications`, so launchers list them. Entries follow the shortcuts as programs are installed or removed. |
| `[desktop]` | `protocols` | `boolean` | `true` | Linux   | Makes Mime the handler of the URL protocols that Windows programs register and that no program of the host answers, so a page of the host's browser can open them. A sign in that ends in the browser comes back to the program this way. With `shortcuts` on, a protocol goes on the entry of its program. A hidden entry is written for the others, and for all of them with `shortcuts` off. |

### Values

- `boolean` accepts `true`, `yes`, `on` and `1`

## How ?

Mime runs its own Windows-compatible kernel inside a virtual machine.
Windows programs load the system libraries of Windows 11, which Mime downloads from Microsoft, and their system calls reach Mime's kernel.

- The [host](src/host/), connects the virtual machine to macOS or Linux. The `mime` command talks over a Unix socket to `mime-vmm`, a background process running the same binary. It uses [Hypervisor.framework](https://developer.apple.com/documentation/hypervisor) on macOS and KVM on x86_64 Linux to run the guest kernel. Graphics run on the host's GPU: the guest's Direct3D is translated to Vulkan, whose calls the host runs on its Vulkan driver, Mime's own on Metal 4 on macOS.
- The [guest kernel](src/guest/ntos/), manages processes, threads, memory, files and the registry. It loads `win32k.sys` to handle window management, input and GDI drawing. When it needs host services, such as file access, window display, networking, audio or GPU work, it makes hypercalls through Mime's [host interface](src/include/mime/abi.h).
- The core libraries, like `ntdll.dll`, `kernel32.dll` and `user32.dll`, are Microsoft's own. Mime ships none of them: they are downloaded from Microsoft's servers on the first start and checked against their hashes.
- The [Mime DLLs](src/guest/), cover what has to reach the host, like Direct3D, and the parts of Windows that are not system files.

The guest kernel runs on the host's processor architecture. On arm64, Mime's `xta64.dll` translates x64 and x86 program code to run on arm64. On x86_64 Linux, x64 code runs directly and 32-bit x86 code runs directly on the WOW64 layer of Microsoft, like on Windows.

See [CONTRIBUTING.md](CONTRIBUTING.md) for build instructions and contribution guidelines.

## Community

If you're running into any issue or asking for any feature, please feel free to [open an issue](https://code.vexcited.com/mime/mime/issues) or [join Mime's Discord server](https://discord.gg/SfH2VgX2aq) to come talk with us!

## License

Mime is licensed under the [GNU Lesser General Public License](LICENSE), either version 2.1 of the License, or (at your option) any later version.

The files of Microsoft that Mime downloads stay under Microsoft's license terms, and Mime's license gives no rights to them.

Mime is not affiliated with Microsoft. Windows is a trademark of Microsoft Corporation.
