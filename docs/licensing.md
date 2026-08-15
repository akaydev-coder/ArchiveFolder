# Licensing notes

This file records engineering constraints and is not legal advice.

## Project code

All files created in this repository are original unless a file says otherwise.
ArchiveFolder is distributed under GPL-3.0-or-later. This keeps derivative
distributions open source, but like every OSI-approved open-source license it
does not prohibit commercial use.

## 7-Zip

The full 7-Zip source is predominantly LGPL 2.1-or-later. Some files use BSD-2
or BSD-3 clauses. RAR decoding also carries the unRAR restriction prohibiting use
of that source to recreate a RAR-compatible compressor.

ArchiveFolder initially consumes an external `7z.dll` through its published C
exports. Distributions must include the applicable 7-Zip notices and provide the
rights/source required by the LGPL for the exact bundled library.

## LZMA SDK

The LZMA SDK is public domain, but it is a reduced subset and is not a replacement
for the full multi-format 7-Zip engine.

## Viksoe reference sources

`adfview_src` is GPL-2.0-or-later and is reference-only for this project.
Other Viksoe sample files contain a custom notice that allows compiled use and
restricts for-profit source redistribution without written consent. Do not copy
those files into the production tree until the project license strategy is
resolved.
