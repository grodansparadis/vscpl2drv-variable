# Install the driver

Packages are attached to each [release](https://github.com/grodansparadis/vscpl2drv-variable/releases), with SHA256SUMS files to check them:

| System | Package |
|--------|---------|
| Raspberry Pi OS 64-bit | `vscpl2drv-variable_x.y.z_arm64.deb` |
| Raspberry Pi OS 32-bit | `vscpl2drv-variable_x.y.z_armhf.deb` |
| Debian, Ubuntu (PC) | `vscpl2drv-variable_x.y.z_amd64.deb`, or the `.tar.gz` for other Linux systems |
| Windows (64-bit) | `vscpl2drv-variable_x.y.z-windows-x64.zip` |
| macOS 11 or later (Apple silicon and Intel) | `vscpl2drv-variable_x.y.z-macos.tar.gz` |

## Linux and the Raspberry Pi

```bash
sudo apt install ./vscpl2drv-variable_x.y.z_arm64.deb
```

The driver is installed as */var/lib/vscp/drivers/level2/libvscpl2drv-variable.so*, the man page as *vscpl2drv-variable(1)* and a sample configuration as */usr/share/vscpl2drv-variable/variable.json*.

Copy the sample configuration to */etc/vscp/* and set the variables you want in it:

```bash
sudo cp /usr/share/vscpl2drv-variable/variable.json /etc/vscp/variable.json
sudo nano /etc/vscp/variable.json
```

The driver logs to */var/log/vscp/vscpl2drv-variable.log* with the sample configuration: the folder must exist and be writable by the user the daemon runs as.

Persistent variables are kept in */var/lib/vscp/vscpl2drv-variable/variables.json* (the `persistence-path` setting). The driver makes the folder if it can: it must be writable by the user the daemon runs as.

## Windows

Unpack the ZIP file. *bin/vscpl2drv-variable.dll* is the driver and *share/vscpl2drv-variable/variable.json* a sample configuration. Put them where your VSCP software expects drivers and configurations, and give the paths in its driver configuration. The driver needs no other DLL. The sample keeps the persistent variables in *C:/ProgramData/vscp/vscpl2drv-variable/*.

## macOS

Unpack the tar.gz file. *lib/libvscpl2drv-variable.dylib* is the driver (one library for Apple silicon and Intel) and *share/vscpl2drv-variable/variable.json* a sample configuration. The library is not signed: if macOS refuses to load it, remove the quarantine mark with `xattr -d com.apple.quarantine libvscpl2drv-variable.dylib`.

## Use with the VSCP daemon

Add the driver to the daemon's configuration file (*/etc/vscp/vscpd.json*), see [Configure the driver](./configure.md), and restart the daemon:

```bash
sudo systemctl restart vscpd
```

## Build from source

See [Build the driver from source](./build.md).

[filename](./bottom-copyright.md ':include')
