#!/usr/bin/env bash
# Xiaomi Pad 7 Pro (muyu / SM8635) Firmware Extraction & Verification Tool
# Extracts and assembles all required proprietary firmware from stock HyperOS
# partitions (/vendor/firmware_mnt/image, /vendor/firmware, /odm/firmware) plus
# upstream linux-firmware (WCN7850 ath12k + QCA Hamilton BT) into the exact
# layout expected by mainline Linux 7.4 and rootfs/build_arch_kde6.sh.
set -euo pipefail

usage() {
  cat <<'EOF'
Usage:
  scripts/extract_firmware.sh \
    --vendor-fw-mnt <dir_or_tar.gz> \
    --vendor-fw     <dir_or_tar.gz> \
    --odm-fw        <dir_or_tar.gz> \
    [--linux-fw     <dir>]          \
    [--out          <output_dir>]

Defaults:
  --out  kernel/firmware
EOF
  exit 1
}

VENDOR_FW_MNT=""
VENDOR_FW=""
ODM_FW=""
LINUX_FW=""
OUT_DIR="kernel/firmware"

while [ $# -gt 0 ]; do
  case "$1" in
    --vendor-fw-mnt) VENDOR_FW_MNT="$2"; shift 2 ;;
    --vendor-fw)     VENDOR_FW="$2"; shift 2 ;;
    --odm-fw)        ODM_FW="$2"; shift 2 ;;
    --linux-fw)      LINUX_FW="$2"; shift 2 ;;
    --out)           OUT_DIR="$2"; shift 2 ;;
    -h|--help)       usage ;;
    *) echo "Unknown arg: $1" >&2; usage ;;
  esac
done

[ -n "$VENDOR_FW_MNT" ] && [ -n "$VENDOR_FW" ] && [ -n "$ODM_FW" ] || usage

TMP_DIR="$(mktemp -d)"
trap 'chmod -R u+w "$TMP_DIR" 2>/dev/null || true; rm -rf "$TMP_DIR"' EXIT

# Resolve input (accepts either a directory or a .tar.gz/.tar archive)
resolve_src() {
  local src="$1" name="$2" sub="$3"
  if [ -d "$src" ]; then
    echo "$src"
  elif [ -f "$src" ]; then
    mkdir -p "$TMP_DIR/$name"
    tar -xf "$src" -C "$TMP_DIR/$name"
    if [ -n "$sub" ] && [ -d "$TMP_DIR/$name/$sub" ]; then
      echo "$TMP_DIR/$name/$sub"
    else
      echo "$TMP_DIR/$name"
    fi
  else
    echo "ERROR: source not found: $src" >&2
    exit 1
  fi
}

MNT_DIR="$(resolve_src "$VENDOR_FW_MNT" mnt image)"
VFW_DIR="$(resolve_src "$VENDOR_FW" vfw firmware)"
OFW_DIR="$(resolve_src "$ODM_FW" ofw firmware)"

mkdir -p "$OUT_DIR/sm8635/muyu" "$OUT_DIR/nanosic" "$OUT_DIR/ath12k/WCN7850/hw2.0" "$OUT_DIR/qca"

# Built-in ELF PIL squasher (.mdt + .bXX -> .mbn), compatible with pil-squasher
squash_pil() {
  local mdt="$1" out_mbn="$2"
  python3 - "$mdt" "$out_mbn" <<'PY'
import os, struct, sys

mdt_path, out_path = sys.argv[1], sys.argv[2]
prefix = mdt_path[:-4] if mdt_path.endswith(".mdt") else mdt_path
with open(mdt_path, "rb") as f:
    hdr = f.read()

ei_class = hdr[4]
if ei_class == 1:  # ELF32
    e_phoff, e_phentsize, e_phnum = struct.unpack_from("<IHH", hdr, 28)
    ph_fmt = "<IIIIIIII"  # p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align
elif ei_class == 2:  # ELF64
    e_phoff = struct.unpack_from("<Q", hdr, 32)[0]
    e_phentsize, e_phnum = struct.unpack_from("<HH", hdr, 54)
    ph_fmt = "<IIQQQQQQ"  # p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align
else:
    raise SystemExit(f"Unsupported ELF class {ei_class} in {mdt_path}")

segs = []
max_end = len(hdr)
for i in range(e_phnum):
    off = e_phoff + i * e_phentsize
    if ei_class == 1:
        p_type, p_offset, _, _, p_filesz, _, p_flags, _ = struct.unpack_from(ph_fmt, hdr, off)
    else:
        p_type, p_flags, p_offset, _, _, p_filesz, _, _ = struct.unpack_from(ph_fmt, hdr, off)
    segs.append((i, p_offset, p_filesz))
    if p_filesz > 0 and p_offset + p_filesz > max_end:
        max_end = p_offset + p_filesz

out = bytearray(max_end)
b00_path = f"{prefix}.b00"
if os.path.exists(b00_path):
    with open(b00_path, "rb") as sf:
        b00 = sf.read()
    out[:len(b00)] = b00
else:
    out[:len(hdr)] = hdr
for i, p_offset, p_filesz in segs:
    if p_filesz == 0:
        continue
    seg_path = f"{prefix}.b{i:02d}"
    if not os.path.exists(seg_path):
        continue
    with open(seg_path, "rb") as sf:
        data = sf.read()
    out[p_offset:p_offset + len(data)] = data

os.makedirs(os.path.dirname(out_path), exist_ok=True)
with open(out_path, "wb") as f:
    f.write(out)
PY
}

echo "[1/5] Extracting ADSP / CDSP / PD-Mapper JSON & QTEE TAs from vendor/firmware_mnt/image..."
cp -a "$MNT_DIR"/adsp.mdt "$MNT_DIR"/adsp.b* "$OUT_DIR/"
cp -a "$MNT_DIR"/adsp_dtb.mdt "$MNT_DIR"/adsp_dtb.b* "$OUT_DIR/"
cp -a "$MNT_DIR"/cdsp.mdt "$MNT_DIR"/cdsp.b* "$OUT_DIR/"
cp -a "$MNT_DIR"/cdsp_dtb.mdt "$MNT_DIR"/cdsp_dtb.b* "$OUT_DIR/"
for j in adspr.jsn adsps.jsn adspua.jsn battmgr.jsn cdspr.jsn; do
  cp -a "$MNT_DIR/$j" "$OUT_DIR/"
done

squash_pil "$MNT_DIR/devauth.mdt" "$OUT_DIR/sm8635/muyu/devauth.mbn"
if [ -f "$MNT_DIR/fpcmuy.mdt" ]; then
  squash_pil "$MNT_DIR/fpcmuy.mdt" "$OUT_DIR/sm8635/muyu/fpcmuy.mbn"
fi

echo "[2/5] Extracting Adreno 735 GPU microcode from vendor/firmware..."
cp -a "$VFW_DIR/gen71100_gmu.bin" "$OUT_DIR/"
cp -a "$VFW_DIR/gen71100_sqe.fw" "$OUT_DIR/"

echo "[3/5] Extracting GPU ZAP, Iris VPU, Touch, Keyboard, Audio Amp from odm/firmware..."
cp -a "$OFW_DIR/gen71100_zap.mbn" "$OUT_DIR/"
cp -a "$OFW_DIR/vpu30_2v.mbn" "$OUT_DIR/"
cp -a "$OFW_DIR/novatek_nt36532_o81_fw_tm.bin" "$OUT_DIR/"
[ -f "$OFW_DIR/novatek_nt36532_o81_fw_csot.bin" ] && cp -a "$OFW_DIR/novatek_nt36532_o81_fw_csot.bin" "$OUT_DIR/"
cp -a "$OFW_DIR/MCU_Upgrade.bin" "$OUT_DIR/nanosic/MCU_Upgrade.bin"
cp -a "$OFW_DIR/aw882xx_acf.bin" "$OUT_DIR/aw88261_acf.bin"

echo "[4/5] Copying WCN7850 Wi-Fi (ath12k) & Bluetooth (QCA Hamilton) from upstream linux-firmware..."
copy_fw_file() {
  local src="$1" dst="$2"
  if [ -f "$src" ]; then
    cp -a "$src" "$dst"
  elif [ -f "${src}.zst" ]; then
    zstd -dq -f "${src}.zst" -o "$dst"
  elif [ -f "${src}.xz" ]; then
    xz -dc "${src}.xz" > "$dst"
  else
    return 1
  fi
}

if [ -n "$LINUX_FW" ]; then
  for f in amss.bin m3.bin board-2.bin regdb.bin; do
    copy_fw_file "$LINUX_FW/ath12k/WCN7850/hw2.0/$f" "$OUT_DIR/ath12k/WCN7850/hw2.0/$f" \
      || echo "WARN: missing $LINUX_FW/ath12k/WCN7850/hw2.0/$f" >&2
  done
  copy_fw_file "$LINUX_FW/ath12k/WCN7850/hw2.0/board.bin" "$OUT_DIR/ath12k/WCN7850/hw2.0/board.bin" 2>/dev/null || true

  copy_fw_file "$LINUX_FW/qca/hmtbtfw20.tlv" "$OUT_DIR/qca/hmtbtfw20.tlv" \
    || echo "WARN: missing $LINUX_FW/qca/hmtbtfw20.tlv" >&2
  copy_fw_file "$LINUX_FW/qca/hmtnv20.bin" "$OUT_DIR/qca/hmtnv20.bin" \
    || echo "WARN: missing $LINUX_FW/qca/hmtnv20.bin" >&2
  for nv in "$LINUX_FW"/qca/hmtnv20.b*; do
    [ -e "$nv" ] || continue
    base="$(basename "$nv")"
    base="${base%.zst}"
    base="${base%.xz}"
    copy_fw_file "$LINUX_FW/qca/$base" "$OUT_DIR/qca/$base" || true
  done
else
  echo "NOTE: --linux-fw not specified; please copy uncompressed ath12k/WCN7850/hw2.0/* and qca/hmt* from upstream linux-firmware."
fi

echo "[5/5] Creating compatibility symlinks (qcom -> ., sm8650 -> .)..."
ln -sfn . "$OUT_DIR/qcom"
ln -sfn . "$OUT_DIR/sm8650"

# Self-check required files
echo "=== Firmware Verification ==="
MISSING=0
for req in \
  adsp.mdt adsp_dtb.mdt cdsp.mdt cdsp_dtb.mdt \
  adspr.jsn adsps.jsn adspua.jsn battmgr.jsn cdspr.jsn \
  gen71100_gmu.bin gen71100_sqe.fw gen71100_zap.mbn \
  vpu30_2v.mbn aw88261_acf.bin \
  novatek_nt36532_o81_fw_tm.bin nanosic/MCU_Upgrade.bin \
  sm8635/muyu/devauth.mbn sm8635/muyu/fpcmuy.mbn \
  ath12k/WCN7850/hw2.0/amss.bin ath12k/WCN7850/hw2.0/m3.bin \
  ath12k/WCN7850/hw2.0/board-2.bin ath12k/WCN7850/hw2.0/regdb.bin \
  qca/hmtbtfw20.tlv qca/hmtnv20.bin; do
  if [ -s "$OUT_DIR/$req" ]; then
    printf "  OK   %s\n" "$req"
  else
    printf "  MISS %s\n" "$req"
    MISSING=$((MISSING + 1))
  fi
done

if [ "$MISSING" -gt 0 ]; then
  echo "ERROR: $MISSING required firmware file(s) missing!" >&2
  exit 2
fi
echo "ALL REQUIRED FIRMWARE VERIFIED OK in $OUT_DIR"
