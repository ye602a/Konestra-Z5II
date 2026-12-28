# KSP1 on the Z5II C 1.20 SD Port

**Experimental, offline and virtual guests only. Physical use remains NO-GO.**
The only SD upgrade payload is `FENESTRA/PORTS/P_D6280B.BIN`. The installed M4 or M5-A plugin and the existing `FENESTRA/BOOT.BIN` must match the hashes in the generated manifest. Keep the two base variants separate.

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

Pass `--peer` to the two card commands when testing a second volume. Only S01 through S08 are probed. The first valid ID CRC wins. Slot 0 always represents Stock Airplane. A valid explicit slot 0 suppresses the legacy request. An absent CFG allows the original REQ path. A malformed CFG blocks that fallback. An old ACTIVE.TMP is never selected, removed or overwritten. It blocks the next exclusive save. Never treat a marker as proof of an active model.

M4 accepts basic 754 packages. The M5-A pack command additionally accepts `--rank`, `--rank-reference`, `--icons` and `--policy`. Supply the independent 48,068-byte stock RANK reference to every command reading ranked files. Icon filenames are 1693.PNG, 169F.PNG, 16A0.PNG and 16A1.PNG, using Gray8 at 72×36, 24×32, 28×36 and 64×32. BH-02d requires RANK at approval. The active device implementation uses the installed BH profile and built-in Top-32 slices. Review output semantics separately before approving any model.

## Build an SD-only Port

After separate offline review, pass the exact reviewed files from outside the card. Repeat `--zsp-approve` up to eight times. No package on the card can enroll itself. An empty approval list leaves only Stock and legacy activation. Build into a new empty directory.

```sh
python3 -B host/build.py --p0 "$Z5II_P0" --zsp-sd m4-furrykon --zsp-approve "$REVIEW/S01.ZSP" --zsp-approve "$REVIEW/S02.ZSP"
python3 -B host/build.py --p0 "$Z5II_P0" --zsp-sd m5a-furrykon --zsp-approve "$REVIEW/S01.ZSP" --zsp-approve "$REVIEW/S02.ZSP"
```

The builder validates the frozen resident before resolving its symbols, projects the shared supervisor into a temporary SD compilation unit, and verifies the Boot digest before publishing. The resulting `build/zsp-sd/<profile>/` contains one Port and its manifest. The normal multi-target build still includes separate QEMU inputs for regression tests.

In Settings, open the 754 row and select the desired slot. The supervisor rechecks package contents and media generation before closing admission. During a switch, selecting the status line refreshes the GUI without queuing a new model. A failed save displays a volatile selection. Low contiguous memory refuses activation and leaves the previous selection in place. Model storage is released after each attempt.

## Reproduce the private guest test

Use the locally locked SDK, compiler, P0, LI, QEMU and reference environment. Set `M5A_PACKAGE` and `M5A_RANK` to the approved private pair. The guest harness changes finite coefficients and uses synthetic PNGs for differentiation. These samples have no model-quality acceptance. Each `--prepare` target must be a new path.

```sh
python3 -B emulation/zsp.py --p0 "$Z5II_P0" --li "$LI" --lab "$LAB" --qemu "$QEMU" --build-dir build/check9 --prepare m4-furrykon switch legacy
python3 -B emulation/zsp.py --p0 "$Z5II_P0" --li "$LI" --lab "$LAB" --qemu "$QEMU" --build-dir build/check12 --prepare m5a-furrykon switch bad legacy observe safe zero telemetry zsp-eject
```

The switch case reboots the same disposable exFAT image, then selects Stock. The bad case corrupts S03 after catalogue discovery. M5-A uses synthetic accelerator replies in anonymous guest memory. Event 27 is a generation change in the disposable guest. These tests cannot certify physical media, actual accelerator execution, optical behavior or power-loss durability.
