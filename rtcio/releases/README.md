# RtcIo build artifacts

`rtcio-4087-unsigned.sys` is the latest local WDK output from `rtcio\rtcio.c`
and `rtcio\rtcio_abi.h` (build identity 4087).

- SHA-256: `A79B965E343B590DE96640F727100166AD175EE1E448FE7DA993B9E739CE558E`
- Signature state: **unsigned**
- Role: development/build comparison only; it is not embedded by the loader.

The loader continues to use the signed build-4087 image at
`tools\loader\nvvhci.sys` (SHA-256
`3BBBC19F8BDAD3D6546CFC5FFE3A7F68318A857F39F8C210051100BAFF3ECA84`).
