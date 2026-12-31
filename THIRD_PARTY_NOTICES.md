# Third-Party Licenses & Upstream Notices

`OnePlusPadPro-WoA` is an unofficial community port for OnePlus Pad Pro (`OPD2404` / `caihong`, SM8650).
Modified / ported for OnePlus Pad Pro (`OPD2404` / SM8650), 2026-12.
The combined work is distributed under **GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`)** — see `LICENSE`.

---

## 1. SharkyWoA-sheng & Component Repositories (`AGPL-3.0-or-later`)

Most Windows kernel-mode drivers, UEFI boot/menu infrastructure, and user-mode GPU/media binaries in the release package are ported from or built directly from the SharkyWoA upstream repositories:

- Main repo: https://github.com/SharkyWoA/SharkyWoA-sheng
- UEFI & Kit:
  - https://github.com/SharkyWoA/UEFI-sheng
  - https://github.com/SharkyWoA/SM8550Kit
- GPU & Graphics User-Mode Drivers (corresponding source for UMD DLLs in Release archives):
  - https://github.com/SharkyWoA/Adreno740-KMD
  - https://github.com/SharkyWoA/Adreno740-UMD-Mesa
  - https://github.com/SharkyWoA/Adreno740-D3D11-DXVK
  - https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D
- Kernel Drivers:
  - https://github.com/SharkyWoA/QcomPower
  - https://github.com/SharkyWoA/SM8550Perf
  - https://github.com/SharkyWoA/QcomAudio
  - https://github.com/SharkyWoA/QcomIris
  - https://github.com/SharkyWoA/QcomCamera
  - https://github.com/SharkyWoA/QcomSensors
  - https://github.com/SharkyWoA/QcomUsb
  - https://github.com/SharkyWoA/QcomWcn7850
  - https://github.com/SharkyWoA/NovatekTouch
  - https://github.com/SharkyWoA/GptGuard

### Upstream Distribution Notice (Carried Forward)
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

---

## 2. UniXNU-caihong (`BSD-2-Clause-Patent`)

Hardware mappings, dual-KTZ8866 backlight register LUT (`CaihongBacklightMap.h`), factory CSOT-NT36532 optical brightness knots, Tinno Pogo keyboard UART protocol references, and macOS 27 `DarwinBootPkg` / `UniXNUPkg` loader definitions reference or adapt material from https://github.com/breezeczz/UniXNU-caihong.

```text
Copyright (c) 2026, UniXNU contributors. All rights reserved.

SPDX-License-Identifier: BSD-2-Clause-Patent

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

Subject to the terms and conditions of this license, each copyright holder
and contributor hereby grants to those receiving rights under this license
a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable
(except for failure to satisfy the conditions of this license) patent
license to make, have made, use, offer to sell, sell, import, and otherwise
transfer this software, where such license applies only to those patent
claims, already acquired or hereafter acquired, licensable by such copyright
holder or contributor that are necessarily infringed by:

(a) their Contribution(s) (the licensed copyrights of copyright holders and
    non-copyrightable additions of contributors, in source or binary form)
    alone; or
(b) combination of their Contribution(s) with the work of authorship to
    which such Contribution(s) was added by such copyright holder or
    contributor, if, at the time the Contribution is added, such addition
    causes such combination to be necessarily infringed.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

---

## 3. Project-Silicium / Mu-Silicium & EDK2 (`BSD-2-Clause-Patent`)

UEFI platform definitions build upon https://github.com/Project-Silicium/Mu-Silicium (`LanaiPkg` / SM8650) and Microsoft Project Mu / TianoCore EDK2.

---

## 4. xiaomi-sheng-thp (`Apache-2.0`) & Linux Kernel Protocol Notes (`GPL-2.0-or-later`)

See `drivers/NovatekTouch/src/NOTICE` for attribution regarding touch coordinate math and hover/stylus calibration derived from https://github.com/ianchb/xiaomi-sheng-thp (`Apache-2.0`) and Novatek NT36532 protocol study.
