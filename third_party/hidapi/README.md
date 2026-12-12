# hidapi (vendored)

Upstream: https://github.com/libusb/hidapi
Version:  **0.16.0** (tag `hidapi-0.16.0`)
License:  see `LICENSE.txt`; the library may be used under the GPLv3, the
          BSD-style, or the original HIDAPI license at the user's discretion.
          This project uses it under the **BSD-style** license (`LICENSE-bsd.txt`).

## Why vendored

`newisp` needs hidapi on macOS and Linux for its USB HID transport. Building
against a system-installed `libhidapi` makes the resulting binary depend on the
exact soname and version present on the build machine: a release binary built
here would refuse to start on a user's machine with a different (or missing)
`libhidapi`. Vendoring the two backend sources makes the binary self-contained
for hidapi itself, and removes the `libhidapi-dev` step from the build and from
CI.

Windows does not use any of this: its HID backend talks to `hid.dll` and
SetupAPI directly (see `src/transport/hid_channel.cpp`).

## What is included, and what is not

Only the files needed to compile the hidraw (Linux) and IOKit (macOS) backends
are kept, with the upstream paths preserved because the sources include each
other by relative path:

    hidapi/hidapi.h                public header
    linux/hid.c                    hidraw backend, Linux and FreeBSD
    mac/hid.c                      IOKit backend, macOS
    mac/hidapi_darwin.h            included by mac/hid.c as "hidapi_darwin.h"
    src/core/hidapi_input_ring.h   included by mac/hid.c as
                                   "../src/core/hidapi_input_ring.h"

Deliberately not vendored:

* the `libusb` and `windows` backends -- unused here; Windows bypasses hidapi
  and the libusb backend would add a libusb dependency.
* the test suite and the CMake/autotools build -- the sources are compiled as
  part of `newisp_transport` instead.

The backends still depend on **system** libraries, which every target system
provides and which cannot reasonably be vendored:

| Platform | System dependency |
|---|---|
| Linux    | `libudev` (normally part of `systemd`/`systemd-devel`) and kernel headers |
| macOS    | IOKit and CoreFoundation frameworks |

## Updating

Download the release tarball for the new tag and replace these files:

    https://github.com/libusb/hidapi/releases

Then update the version above, rebuild, and check the Linux and macOS
transport tests. **The relative paths must be preserved.** Both backends include
their supporting headers by relative path -- `mac/hid.c` pulls in
`"hidapi_darwin.h"` and `"../src/core/hidapi_input_ring.h"` -- and upstream
documents that embedding applications have to keep those headers at exactly
those paths. If a newer release adds an include, the build fails with a clear
"file not found" rather than silently misbehaving; copy the missing header in
and note it in the table above.
