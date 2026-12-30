#!/usr/bin/env python3
"""从已授权的本地数据包准备本地资源（含 ONNX 视觉识别模型，不含原版二进制/联网 AI）。"""
import os
import shutil
import zipfile
from pathlib import Path

SRC = Path(r"C:/Tools/aramlab-extract")
DST = Path(__file__).resolve().parent.parent


def unpack(zip_path: Path, out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path) as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            target = out_dir / info.filename
            target.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info) as src, open(target, "wb") as dst:
                shutil.copyfileobj(src, dst)
    print(f"unpacked {zip_path.name} -> {out_dir}")


def main():
    data = DST / "data"
    assets = DST / "assets"
    data.mkdir(parents=True, exist_ok=True)
    (assets / "mascot").mkdir(parents=True, exist_ok=True)
    (assets / "fonts").mkdir(parents=True, exist_ok=True)

    # 统计包保持压缩，由主进程按需读取（约 105 MB 解压体积）
    shutil.copy2(SRC / "data" / "stats.zip", data / "stats.zip")
    for name in ("snapshot.json", "app-settings.example.json"):
        shutil.copy2(SRC / "data" / name, data / name)

    unpack(SRC / "data" / "resources-zh-CN.zip", data / "resources")
    unpack(SRC / "data" / "assets.zip", assets / "pack")

    for name in ("green-normal.webp", "green-happy.webp", "green-alert.webp",
                 "pink-normal.webp", "red-alert.webp"):
        shutil.copy2(SRC / "webui" / "mascot" / name, assets / "mascot" / name)
    for f in (SRC / "webui" / "fonts").glob("*.woff2"):
        shutil.copy2(f, assets / "fonts" / f.name)

    # 本地 ONNX 视觉识别模型（卡牌检测 + OCR），不含任何大模型/联网 AI
    models = DST / "models"
    models.mkdir(parents=True, exist_ok=True)
    for name in ("augment-card-detector.onnx", "PP-OCRv6_det_small.onnx",
                 "PP-OCRv6_small_rec.onnx", "ocr-characters.txt", "ocr-ctc-labels.json", "metadata.json"):
        shutil.copy2(SRC / "models" / name, models / name)

    print("prepare-data done (local ONNX vision models included, no original binaries)")


if __name__ == "__main__":
    main()
