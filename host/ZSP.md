# KSP1 on the Z5II C 1.20 SD Port

**Experimental, offline and virtual guests only. Physical use remains NO-GO.**
## Fixed-veneer v0.5.0 guest

Build the independent Release or Dev image with `host/build.py --profile release`
or `--profile dev`, supplying the locked `--p0` and optional `--light-stacks`.
Keep its loader, BOOT and Port together. The new profiles require their own
NOR image. Neither is an SD upgrade over an installed M4 or M5-A loader.

The default policy scans `FENESTRA/SUBJECT/S01.ZSP` through `S08.ZSP` on
the selected card. Optional `--zsp-strict` requires at least one
`--zsp-approve`. The builder writes approved-key fixtures under
`build/strict/<profile>/` and keeps the open profile in its own directory.
A reviewed header is still subject to full validation.
The supervisor reopens the selected file and publishes an SD-backed record
with both the model digest and 24 independent block digests. The offline
consumer does not activate a camera accelerator or replace live AF buffers.
A valid `FURRYKON/ACTIVE.CFG` binds the cold selection to its package key.

U31 creates `FENESTRA/B_D6280B.FLG` before reading BOOT. An existing
marker blocks the handoff even if there are no WLM packages. Only a completed
startup removes the marker owned by that boot. `VNVM.ON` is ignored.
Only Dev exposes the static PTP descriptor and checks `FURRYKON/OBSERVE.FLG`.
The remaining sections describe the historical SD-only upgrade.

## M4 and M5-A upgrade

The only SD upgrade payload is `FENESTRA/PORTS/P_D6280B.BIN`. The installed M4 or M5-A plugin and the existing `FENESTRA/BOOT.BIN` must match the hashes in the generated manifest. Keep the two base variants separate.

## SD module compatibility

The SD Port reads portable WLM v2 (two 64 KiB stacks) and v3 (explicit
stacks). An optional `--light-stacks` on `--m3-sd` or a full M4 / M5-A
emulator build uses 32 KiB native and 8 KiB user for Hello, Demo and
the private-file probe. The calibrated workload and existing v2 packages
keep their original headers. Old v2-only Ports require v2 packages.
The SD-only ZSP output contains the Port alone. Its manifest records
supported headers separately from the locked SDK profile.

The loader checks both v3 sizes, the package identity and the existing
memory admission limits. Each stack must be page aligned, at most 8 MiB
and at least 32 KiB native or 4 KiB user. The complete session must also
fit the 8 MiB session cap and the current General pool budget. Page tables
cover the loaded Core and Port plus the worst alignment of the session.
An uncertain plan keeps the SDK allocation. Only a module name may contain
a DOS numeric suffix such as `debugb~1.wlm`. That spelling cannot identify
a private data directory or a service.

With one or more eligible modules, the supervisor must create and verify
`FENESTRA/B_D6280B.FLG` before launching any worker. A stale flag, an
unavailable write or an uncertain card suppresses all WLM launches.
The supervisor clears only its own flag after successful attach. A stale
flag persists across reboots. To retry in a disposable image, inspect
the modules and remove this file explicitly while the image is offline.
This protects WLM initialization only. It does not cover later execution,
the earlier ZSP first poll or physical power-loss durability.

Private truncate deletes the validated file then creates it exclusively.
A failed create can leave it absent. VNVM writes only the alternate
journal copy. Subject persistence retains its checked temporary-name and
rename protocol.

## Prepare an offline card image

Use Python 3.10 or later. The pack tool uses only the standard library. The trusted reference is the **raw stock** 1,540,550-byte payload. The input subject is a complete 1,540,614-byte Z8M1 file. Omitting the reference selects the all-zero synthetic test baseline. All names in these examples refer to a private scratch directory.

```sh
mkdir -p "$IMAGE/FENESTRA/SUBJECT"
p="$IMAGE/FENESTRA/SUBJECT/S01.ZSP"
python3 -B host/zsp_pack_tool.py pack --reference "$STOCK" --id sample.1 --en "Suit 1" --zh "兽装1" "$Z8M1" "$p"
python3 -B host/zsp_pack_tool.py inspect --reference "$STOCK" "$p"
python3 -B host/zsp_pack_tool.py verify --reference "$STOCK" "$p"
python3 -B host/zsp_pack_tool.py list-card --reference "$STOCK" "$IMAGE"
python3 -B host/zsp_pack_tool.py select --reference "$STOCK" "$IMAGE" 1
python3 -B host/zsp_pack_tool.py select --reference "$STOCK" "$IMAGE" 0
```

Pass `--peer` to the two card commands when testing a second volume. Only S01 through S08 are probed. The first valid ID CRC wins. Slot 0 always represents Stock Airplane. A valid explicit slot 0 suppresses the legacy request. An absent CFG allows the original REQ path. A malformed CFG blocks that fallback. An old ACTIVE.TMP is never selected, removed or overwritten. The host tool requires an unused ACTIVE.TMP. The camera supervisor holds the filesystem lock, skips occupied names and tries ACTIVE.TMP followed by ACTIVE.TM1 through ACTIVE.TM9. If all ten are occupied or any probe fails, the save fails. Only ACTIVE.CFG is read on boot. The device checks both temporary and final records by reading them back. Physical rename and power-loss behavior remain unverified. Never treat a marker as proof of an active model.

M4 accepts basic 754 packages. The M5-A pack command additionally accepts `--rank`, `--rank-reference`, `--icons` and `--policy`. Supply the independent 48,068-byte stock RANK reference to every command reading ranked files. Icon filenames are 1693.PNG, 169F.PNG, 16A0.PNG and 16A1.PNG, using Gray8 at 72×36, 24×32, 28×36 and 64×32. BH-02d requires RANK at approval. The active device implementation uses the installed BH profile and built-in Top-32 slices. Review output semantics separately before approving any model.

## Build an SD-only Port

After separate offline review, pass the exact reviewed files from outside the card. Repeat `--zsp-approve` up to eight times. No package on the card can enroll itself. An empty approval list leaves only Stock and legacy activation. Build into a new empty directory.

```sh
python3 -B host/build.py --p0 "$Z5II_P0" --zsp-sd m4-furrykon --zsp-approve "$REVIEW/S01.ZSP" --zsp-approve "$REVIEW/S02.ZSP"
python3 -B host/build.py --p0 "$Z5II_P0" --zsp-sd m5a-furrykon --zsp-approve "$REVIEW/S01.ZSP" --zsp-approve "$REVIEW/S02.ZSP"
```

The builder validates the frozen resident before resolving its symbols, projects the shared supervisor into a temporary SD compilation unit, and verifies the Boot digest before publishing. The resulting `build/zsp-sd/<profile>/` contains one Port and its manifest. The normal multi-target build still includes separate QEMU inputs for regression tests.

In Settings, the 754 row opens a selector only if at least one approved subject was discovered. A legacy activation is labeled “Legacy 754”. The supervisor rechecks the package and media generation before closing admission. Selecting the status line refreshes the GUI without queuing a model. A successful live switch followed by a failed save is marked volatile. Model storage is released after each attempt.

If the model will not fit above the existing Pool 0 floor, a manual selection gets a second, streaming review in the existing 8 KiB control buffer. Only a fully reviewed and approved choice may be saved. “Saved - reboot to apply” / “已保存 重启生效” means the on-card intent changed and the current live model, accelerator state and icons remain in place. Normal startup must still admit that choice. A busy icon bank stays protected until both pools retire it. “Exit menu & retry” / “退回取景再试” asks the user to return to the viewfinder so the native clear can run, then reopen Settings.

For M5-A, the frozen cycle counter M5Diag.restores includes successful mode 3 selections (754 with BH disabled). The Port records that subset separately in zsp_log.basic. Read the active slot and FK commit/rollback counters to determine whether the live model returned to Stock. A cold KSP1 BUSY retains the KAC1 owner during the four backoff polls and retries the same slot on the fifth poll. It cannot fall through to a legacy REQ.

## Reproduce the private guest test

Use the locally locked SDK, compiler, P0, LI, QEMU and reference environment. Set `M5A_PACKAGE` and `M5A_RANK` to the approved private pair. The guest harness changes finite coefficients and uses synthetic PNGs for differentiation. These samples have no model-quality acceptance. Each `--prepare` target must be a new path.

```sh
python3 -B emulation/zsp.py --p0 "$Z5II_P0" --li "$LI" --lab "$LAB" --qemu "$QEMU" --build-dir build/check9 --prepare m4-furrykon switch legacy
python3 -B emulation/zsp.py --p0 "$Z5II_P0" --li "$LI" --lab "$LAB" --qemu "$QEMU" --build-dir build/check12 --prepare m5a-furrykon switch bad legacy observe safe zero telemetry zsp-eject cycle low low-bad busy busy-stuck
```

For a separate RC2.1 guest regression, set `BASE` to a clean pre-change
M3 SD build with the same SDK and firmware. The test changes only known
file extents in a temporary image. The three comparison boots use the old
Port with v2, the new Port with v2 and the same new Port with v3.

```sh
python3 -B host/build.py --p0 "$Z5II_P0" --m3-sd --out build/check-v2
python3 -B host/build.py --p0 "$Z5II_P0" --m3-sd --light-stacks --out build/check-v3
python3 -B emulation/m3_hardening.py --p0 "$Z5II_P0" --li "$LI" --lab "$LAB" --qemu "$QEMU" --baseline "$BASE" --current build/check-v2 --light build/check-v3 compare mixed short invalid probe stale
```

The switch case reboots the same disposable exFAT image, then selects Stock. The bad case corrupts S03 after catalogue discovery. The low case exercises three WLMs, an occupied ACTIVE.TMP, a deferred choice and same-card reboot. The low-bad case damages the target before streaming review. The cycle case exits to the viewfinder between two selections and checks both icon retirement counters. The busy cases inject pre-close refusal once or throughout the retry window. Use a separate M5-A build directory and the basic case to test a 754-only package and mode 3 accounting. M5-A uses synthetic accelerator replies in anonymous guest memory. Event 27 is a generation change in the disposable guest. These tests cannot certify physical media, actual accelerator execution, optical behavior or power-loss durability.
