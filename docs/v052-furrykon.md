# Z5II C 1.20 · v0.5.2-furrykon

**Offline engineering target. Physical camera NO-GO pending Cold-Start Red-Team GO.**
The build emits experimental manifests with `hardware_target=false`. A successful
guest run cannot confirm accelerator inference, physical hot removal, optical
tracking, USB transport or cold-start behavior on a body.

## Layout

Both `v052-furrykon-dev` and `v052-furrykon-release` require exactly these physical
NOR units, checked by the packer and independently replayed by the test reader.

```text
31 46 47 51 60 71 98 128 201 207 214 215 228 252 256 269
```

The five additions to the Wave 1 Dev footprint are 47, 201, 252, 256 and 269.
Release retains U128 for read-only diagnostics. U29 must compare byte-for-byte
with stock. U214 keeps the single Wave 1 SysC path. The former five VNVM sites
are absent. U31 below `0x401f8000` holds the read-only icon, telemetry, AF and
IPU bridges. Mutable state and the observer live in pinned DDR.

| Offset from 0x401ff000 | Meaning |
| --- | --- |
| +6c0 | Tombstone |
| +750, +754 | Existing Wave 1 slots |
| +760, +768, +770, +778 | Reserved for existing functionality |
| +780 | Pinned AF owner |
| +788 | IPU and AF dispatch |
| +790 | Read-only snapshot callback |
| +798 | Icon callback |

The 23 IPU instruction sites change 89 bytes. The transfer runs under a closed,
drained gate. Reset, model and optional rank readback, release and RX1/TX5/RX5
must succeed before publication. A policy-only switch checks the committed
image and model CRC under the gate and can reuse the allocation. Failed writes
recover from factory ROM or leave the service isolated. Eject revokes the
icon and AF paths and requests the factory transfer.

The Pool 0 arbiter parks preview and waits at most 64 ticks for outstanding
references and dirty buffers. It checks the 1,588,736-byte contiguous request
and 128-byte reserve before allocating, then checks actual free space again.
Free space must remain strictly greater than 7,864,320 bytes. A blocked drain,
fragmentation, insufficient space or an unparkable Z7 claim returns `Z_BUSY`.
Wave 1 supplies no live Z7 detach callback.

## Subject service

Build against the five headers in `docs/rfc/subject-service/include` at
`YCX81/z8-extended@1e5a226fa2950cf1676916c7093b6bd0adaa76ed`. Set `E7_RFC`
to that subject-service directory, including its tests. The default is
`build/rfc`. The checked list in `port-z5ii/v052/rfc.lock` identifies the
public header revisions. The freestanding projection casts unsigned enum masks
for Clang conversion diagnostics. Host tests compile the upstream originals.

The rev5 Port resolves a single explicit AF API0/rev2 binding
`{0x6fd05601, 0x280d0, 754, "bh-02d"}` for `ye602a.furrykon`. Weights are open.
A registration mismatch, changed parts or the disabled master selects basic
on a supported layout. Unsupported or malformed inputs fail before activation.
The shared C strategy in `port-z5ii/e7_af_bh02d/` owns the portable callbacks
and v1.1.0 test vectors under `GPL-3.0-only OR CC-BY-NC-SA-4.0`.
The PolyForm Port negotiates the session and calls its small-eye policy.
The relocated M5-A routines remain the sole native eye, ROI and manual writers.
Portable `pick` is exercised by the C harness. Its per-frame decisions are not
a second writer in the native camera path.

Slot 0 means factory airplane. Slots 1–8 use `FENESTRA/SUBJECT/S01.ZSP` through
`S08.ZSP`. The parser chooses ZSP2 or KSP1 from the magic. If S01 is absent,
the legacy filename search order is `FWEXT/PCNNP754.BIN`,
`FENESTRA/SUBJECT/PCNNP754.BIN`, then card-root `PCNNP754.BIN`.
Z8M1 remains a validated legacy path. The loader verifies layout, bounds,
frozen regions, FP16 data and CRC. ZSP2 uses a 256-byte header and 1,506,336
physical bytes. Reconstruction against ROM yields 1,540,550 bytes.
The optional `rank-table-v1` role is data only. For external rank files,
`S01.RNK` contains 48,068 bytes and `S01.CRC` holds little-endian body and
rank CRC32 values. Omit both to use factory calibration. No SD strategy code
or model digest allowlist is required.

`FURRYKON/AF.CFG` is independent of UX51. The little-endian 16-byte record has
magic AFC1, u16 version 1, u16 length 16, slot, BH enable, wolf enable, zero,
then CRC32 of the first 12 bytes. A missing file leaves the factory model
selected. The packager emits S01 with both switches on. The AF page shows
BHP1 state and entry, publish and hold counts (E, P, H). Reopen the page or
select the diagnostic row to refresh. The read-only PTP operation `0x94f0`
accepts `0x4d354131` for M5A1 (4,096 bytes) and `0x42485031` for BHP1 (136 bytes).
BHP1 contains the wire tag, version 1, 30 counters, active flag and the R228
counter order in `v052/af.h`. Sequence and generation protect the internal
snapshot. Direct path counters come from the relocated instructions and gate.

## Local reproduction

Use the existing private Wave 1 and M5-A build inputs, the C120 dump `P0`,
the matching `LI` image and the V4.1_B `MODEL`. Keep `TMPDIR` under `build/`,
disable Python bytecode and set `PYTHONPATH` to host, tools, tests, emulation
and the local ARM64 dependencies. Set `Z5II_P0` to the same file as `P0`.
The host suite uses `M5A_RANK` as a compatible pure-data fixture and the
adjacent legacy PCNNP754_V4.BIN. Omit `--rank` in a separate packager run
for the factory-table variant. The package trees are alternatives.

```bash
python3 -B host/pack_v41b_subject.py --p0 "$P0" --model "$MODEL" \
    --rank "$M5A_RANK" --out build/v052-tests/cards
bash tests/v052_host.sh
for p in v052-furrykon-dev v052-furrykon-release; do
    python3 -B host/build.py --p0 "$P0" --m1 --m1-profile "$p" --out "build/$p"
    python3 -B host/build_m1_zplugin.py --p0 "$P0" --profile "$p" \
        --build "build/$p" --out "build/$p/$p.zplugin"
done
python3 -B tests/v052_release.py
python3 -B tests/v050_arm64.py --build-dir build \
    --profile v052-furrykon-dev --profile v052-furrykon-release
python3 -B emulation/v050_guest.py v052-furrykon-dev af-busy --build-dir build
python3 -B emulation/v050_guest.py v052-furrykon-dev af-eject --af-controls --build-dir build
python3 -B emulation/v050_guest.py v052-furrykon-release af-eject --build-dir build \
    --subject-dir build/v052-tests/cards/KSP1
```

The plugin builder uses exclusive creation. Preserve a prior build before
running a second build. QEMU uses the existing lab, kernel and NAND fixtures.
The `af-busy` run provides no accelerator responses. The `af-eject` runs
supply anonymous guest-only RX notifications, suppress native jobs with
no completion source and inject the SysC removal event. They exercise the
actual Port, storage, FIFO, state transitions and rollback. The response
fixture is excluded from all distributed binaries.
