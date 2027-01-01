# ada 4.1.1

WHATWG URL parser, single-header release files. The only change is the marker
` (secret-scan: allow)` at the end of the comment lines that hold the example address
`user:pass` at example.com. To compare with the release:

```bash
sed 's/ (secret-scan: allow)$//' ada.h | sha256sum
```


- Source: <https://github.com/ada-url/ada/releases/tag/v4.1.1>
- License: MIT or Apache-2.0
- Release SHA-256 `ada.cpp`: `e693ea65504493eda3a8bbdd0453819256dcace6a50a0f46a8ab1db330f2e98a`
- Release SHA-256 `ada.h`: `99fa32a2e31a61e17598775d9166d7e5b7e648b31e5f4b3b27de59dfb2951bf3`

Used only by `src/WebOrigin.cpp`.
