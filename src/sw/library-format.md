# Software list format

A device's software list is the `"software"` object in its `.json` file in `Device List`.
The Software tab reads and writes it; *Import...* copies it from another device's file.

```json
"software": {
  "categories": ["Browsers", "Utilities"],
  "entries": [
    {
      "id": "6f1c2a9e-0d3b-4c6e-9a51-2f6b8c7d1e00",
      "name": "7-Zip",
      "category": "Utilities",
      "description": "File archiver",
      "builds": [
        {
          "label": "64-bit",
          "version": "24.08",
          "os": [],
          "arch": ["x64"],
          "urls": ["https://www.7-zip.org/a/7z2408-x64.exe"],
          "fileName": "7z2408-x64.exe",
          "size": 1636864,
          "sha256": "",
          "silentArgs": "/S"
        }
      ]
    }
  ]
}
```

## Fields

**Entry**: `id` (generated), `name`, `category`, `description`, `notes` (your own notes),
`step` (1 = get first, 2 = after that, ...; several programs can share a step; 0 = no step), `website`
(opened by *Open website*, http/https only), `builds` (one or more downloads).

**Build** (one downloadable file):

| Field | Meaning |
|---|---|
| `label` | Optional note shown in lists, e.g. `"XP build"` |
| `version` | Version text |
| `os` | Windows versions it is for: `xp`, `vista`, `7`, `8`, `8.1`, `10`, `11`. Empty = all |
| `arch` | `x86` (32-bit) and/or `x64` (64-bit). Empty = any. 32-bit builds are also used on 64-bit Windows if no 64-bit build exists |
| `urls` | Direct download links; the first is used, the others are mirrors tried on failure. May be empty if there is only a download page |
| `pageUrl` | Download page for this version, opened in the browser (right-click > *Open download page*). Used instead of downloading when `urls` is empty |
| `fileName` | Name to save as (defaults to the last part of the URL) |
| `size` | Size in bytes, 0 = unknown |
| `sha256` | Expected SHA-256 (64 hex characters), empty = unknown (filled in after the first download) |
| `silentArgs` | Switches for unattended install, e.g. `/S`, `/quiet /norestart` (`.msi` files run via `msiexec /i`) |

When several builds suit a PC, the one matching the architecture exactly wins; on a tie the
first in the list is used.

## Writing a list by hand

The loader is forgiving so lists are easy to write by hand:

* Simple entries may put the download fields directly on the entry instead of a `builds` list
  (`"version"`, `"url"` or `"urls"`, `"os"`, `"arch"`, ...).
* `os` / `arch` may be a comma-separated string: `"os": "xp, 7"`, `"arch": "64-bit"`.
  `"Windows 7"`, `"win10"`, `"all"`, `"amd64"`, `"32bit"` etc. are understood.
* A missing `id` is generated; a missing category becomes `Uncategorized`.
* Unknown keys are preserved when the app saves the list.
