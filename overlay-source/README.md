# Current ROB RUN Overlay Source

This directory contains the source used for the current Stage 21 overlay build.
It is kept in-repository so a clean clone does not depend on the developer's
separate `RR-Studio-External-Source` folder.

## Build

From this directory, run:

```bat
build_port.bat
```

The root `build_loader.bat` builds this overlay automatically and embeds the
result together with the signed RtcIo build-4087 payload. Set `RR_OVERLAY_SOURCE`
only when intentionally overriding this checked-in source tree.

Dear ImGui is shared with `..\recon\third_party\imgui`; the active overlay uses
the Win32 and Direct3D 11 backends. The optional legacy WebView2 menu and its
local SDK binaries are not part of this active build.

## Driver relationship

The user-mode overlay source uses the MouClass injection IOCTL and has a
`SendInput` fallback when repeated driver delivery attempts fail. The signed
driver embedded by the loader remains `tools\loader\nvvhci.sys`.

`rtcio\releases\rtcio-4087-unsigned.sys` is a locally built, unsigned WDK
artifact from `rtcio\rtcio.c`; it is included for source/build comparison only
and is not the loader's signed deployment payload.
