#!/usr/bin/env python3
"""导入海克斯资料（官方离线数据包 .zip 或单个资料 .json），覆盖旧版并重建派生数据。

用法:
  python import-pack.py --root <项目根目录> --file <资料包.zip|资料.json>

支持的输入:
  1. 官方“海克斯离线数据包” zip（内含 stats.zip / assets.zip / resources-zh-CN.zip / snapshot.json）
  2. 直接包含 augments-brief.json / champion-stats.json / augment-ratings.json / catalog.json 的 zip
  3. 单个资料 JSON（按内容自动识别类型）

成功后写入 <root>/data/_import-result.json 供原生程序读取。
"""
import argparse
import hashlib
import io
import json
import os
import shutil
import sys
import time
import zipfile
from collections import defaultdict
from pathlib import Path

try:
    from PIL import Image
except Exception:  # Pillow 缺失时仍可导入数据，只是不刷新图标
    Image = None


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def find_member(names, suffix):
    """按 basename/后缀查找 zip 成员，返回第一个匹配项。"""
    suffix = suffix.replace("\\", "/").lower()
    for n in names:
        nn = n.replace("\\", "/").lower()
        if nn == suffix or nn.endswith("/" + suffix):
            return n
    return None


def find_member_ci(zf, suffix):
    name = find_member(zf.namelist(), suffix)
    if name is None:
        raise KeyError(f"压缩包中缺少 {suffix}")
    return name


def safe_extract(zf: zipfile.ZipFile, dest: Path):
    dest = dest.resolve()
    for info in zf.infolist():
        if info.is_dir():
            continue
        name = info.filename.replace("\\", "/")
        if name.startswith("/") or ".." in Path(name).parts:
            continue
        target = (dest / name).resolve()
        try:
            target.relative_to(dest)
        except ValueError:
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        with zf.open(info) as src, open(target, "wb") as dst:
            shutil.copyfileobj(src, dst)


def write_json(path: Path, obj, pretty=False):
    tmp = path.with_suffix(path.suffix + ".tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        if pretty:
            json.dump(obj, f, ensure_ascii=False, indent=2)
        else:
            json.dump(obj, f, ensure_ascii=False, separators=(",", ":"))
    os.replace(tmp, path)


def tooltip_text(tooltip):
    if not tooltip or not isinstance(tooltip.get("blocks"), list):
        return ""
    return " ".join(
        "".join(s.get("text") or s.get("label") or "" for s in (b.get("spans") or []))
        for b in tooltip["blocks"]
    ).strip()


def build_ratings(augments, details):
    """与 scripts/build-ratings.py 相同的聚合逻辑，输入改为内存中的 details 字典。"""
    global_rows = {}
    by_champion = {}
    combo_agg = defaultdict(lambda: [0.0, 0])
    best_champions = defaultdict(list)

    for cid, d in details.items():
        champ_win = ((d.get("champion") or {}).get("stats") or {}).get("winRate", 0.5)
        champ_name = CHAMP_NAMES.get(cid, f"#{cid}")
        rows = []
        for row in (d.get("augments") or {}).get("all") or []:
            aid = str(row["id"])
            info = AUGMENTS_RES.get(aid, {})
            entry = {
                "id": aid,
                "rank": row.get("rank"),
                "tier": row.get("tier"),
                "winRate": row.get("winRate"),
                "augmentWinRate": row.get("augmentWinRate"),
                "augmentRank": row.get("augmentRank"),
                "augmentTier": row.get("augmentTier"),
                "sampleCount": row.get("sampleCount", 0),
                "pickRate": row.get("pickRate", 0),
                "availableStages": row.get("availableStages", []),
                "delta": round((row.get("winRate") or 0) - champ_win, 4),
            }
            rows.append(entry)

            n = row.get("sampleCount", 0) or 0
            prior = row.get("augmentWinRate") or 0.5
            entry["score"] = round(((row.get("winRate") or prior) * n + prior * 400) / (n + 400), 4)

            g = global_rows.setdefault(aid, {
                "id": aid,
                "name": info.get("name", f"#{aid}"),
                "slug": info.get("slug", ""),
                "icon": info.get("icon"),
                "rarity": info.get("rarity"),
                "tooltip": tooltip_text(info.get("tooltip")),
                "augmentWinRate": row.get("augmentWinRate"),
                "augmentRank": row.get("augmentRank"),
                "augmentTier": row.get("augmentTier"),
                "sampleCount": 0,
                "pickRate": 0,
                "championCount": 0,
                "availableStages": set(),
            })
            g["sampleCount"] += n
            g["pickRate"] += row.get("pickRate", 0)
            g["championCount"] += 1
            g["availableStages"].update(row.get("availableStages", []) or [])

            if n >= 500 and (row.get("winRate") or 0) >= 0.5:
                best_champions[aid].append({
                    "id": cid, "name": champ_name,
                    "winRate": row.get("winRate"), "sampleCount": n,
                    "delta": entry["delta"],
                })

        rows.sort(key=lambda r: (-(r.get("score") or 0), -(r.get("sampleCount") or 0)))
        by_champion[cid] = rows

        for combo in (d.get("augmentCombinations") or []):
            ids = sorted(str(x) for x in (combo.get("augmentIds") or []))
            if len(ids) != 2:
                continue
            key = "|".join(ids)
            n = combo.get("sampleCount", 0) or 0
            agg = combo_agg[key]
            agg[0] += (combo.get("winRate") or 0.5) * n
            agg[1] += n

    for g in global_rows.values():
        g["availableStages"] = sorted(g["availableStages"])
        g["pickRate"] = round(g["pickRate"] / max(1, g["championCount"]), 4)
        g["bestChampions"] = sorted(
            best_champions.get(g["id"], []), key=lambda x: (-x["winRate"], -x["sampleCount"])
        )[:6]

    combinations = []
    for key, (wsum, n) in combo_agg.items():
        if n < 50:
            continue
        a, b = key.split("|")
        combinations.append({
            "ids": [a, b],
            "names": [global_rows.get(a, {}).get("name", f"#{a}"), global_rows.get(b, {}).get("name", f"#{b}")],
            "winRate": round(wsum / n, 4),
            "sampleCount": n,
        })
    combinations.sort(key=lambda x: (-x["winRate"], -x["sampleCount"]))

    for aid, info in AUGMENTS_RES.items():
        if aid not in global_rows:
            global_rows[aid] = {
                "id": aid, "name": info.get("name", f"#{aid}"), "slug": info.get("slug", ""),
                "icon": info.get("icon"), "rarity": info.get("rarity"),
                "tooltip": tooltip_text(info.get("tooltip")),
                "augmentWinRate": None, "augmentRank": None, "augmentTier": None,
                "sampleCount": 0, "pickRate": 0, "championCount": 0,
                "availableStages": [], "bestChampions": [],
            }

    return {
        "source": "data/stats.zip (all) + data/resources/zh-CN/resources/augments.json",
        "global": global_rows,
        "byChampion": by_champion,
        "combinations": combinations[:300],
    }


AUGMENTS_RES = {}
CHAMPIONS_RES = {}
CHAMP_NAMES = {}


def build_brief(ratings):
    brief = {}
    for aid, g in ratings["global"].items():
        n = g.get("sampleCount") or 0
        low = n <= 0 or g.get("augmentRank") is None
        item = {
            "name": g.get("name") or f"#{aid}",
            "icon": g.get("icon") or "",
            "rarity": g.get("rarity") or "",
            "slug": g.get("slug") or "",
            "winRate": g.get("augmentWinRate") if g.get("augmentWinRate") is not None else 0,
            "pickRate": g.get("pickRate") if g.get("pickRate") is not None else 0,
            "tier": "—" if low else (g.get("augmentTier") or "D"),
            "rank": 999 if low else g.get("augmentRank"),
            "sampleCount": n,
        }
        if low:
            item["lowSample"] = True
        brief[aid] = item
    return brief


def build_champion_stats(rankings, details, champion_skills):
    out = {}
    for row in rankings:
        cid = str(row.get("id"))
        res = CHAMPIONS_RES.get(cid, {})
        det = details.get(cid, {})
        st = ((det.get("champion") or {}).get("stats") or {})
        summoners = []
        for s in (det.get("summoners") or [])[:3]:
            spells = []
            for sp in s.get("spells") or []:
                spells.append(sp.get("id") if isinstance(sp, dict) else sp)
            summoners.append({
                "spells": spells,
                "winRate": s.get("winRate"),
                "sampleCount": s.get("sampleCount"),
            })
        skills = []
        for sk in (det.get("skills") or [])[:3]:
            skills.append({
                "order": sk.get("order"),
                "winRate": sk.get("winRate"),
                "sampleCount": sk.get("sampleCount"),
            })
        entry = {
            "id": cid,
            "name": res.get("name", f"#{cid}"),
            "title": res.get("title", ""),
            "slug": res.get("slug", ""),
            "winRate": row.get("winRate"),
            "pickRate": row.get("pickRate"),
            "sampleCount": row.get("sampleCount"),
            "rank": row.get("rank"),
            "tier": row.get("tier"),
            "kda": st.get("kda"),
            "kp": st.get("killParticipation"),
            "damageShare": st.get("damageShare"),
            "blueWinRate": row.get("blueWinRate"),
            "redWinRate": row.get("redWinRate"),
            "summoners": summoners,
            "skills": skills,
        }
        out[cid] = entry
    return out


def convert_icons(assets_zf, root: Path, augments, champions):
    if Image is None:
        return -1
    names = assets_zf.namelist()
    by_suffix = {}
    for n in names:
        by_suffix[n.replace("\\", "/").lower()] = n

    def read_asset(path):
        if not path:
            return None
        key = path.replace("\\", "/").lower()
        name = by_suffix.get(key)
        if name is None:
            name = find_member(names, key)
        if name is None:
            return None
        return assets_zf.read(name)

    aug_dir = root / "data" / "icons" / "augment"
    champ_dir = root / "data" / "icons" / "champion"
    aug_dir.mkdir(parents=True, exist_ok=True)
    champ_dir.mkdir(parents=True, exist_ok=True)

    def save_png(raw, target):
        if not raw:
            return False
        try:
            im = Image.open(io.BytesIO(raw)).convert("RGBA")
            im.save(target, "PNG", optimize=True)
            return True
        except Exception:
            return False

    count = 0
    for aid, info in augments.items():
        if save_png(read_asset(info.get("icon")), aug_dir / f"{aid}.png"):
            count += 1
    for cid, info in champions.items():
        if save_png(read_asset(info.get("icon")), champ_dir / f"{cid}.png"):
            count += 1
    return count


def identify_json(obj):
    if not isinstance(obj, dict):
        return None
    if "global" in obj and "byChampion" in obj:
        return "augment-ratings"
    if "champions" in obj and "augments" in obj and "version" in obj:
        return "catalog"
    vals = list(obj.values())
    sample = [v for v in vals[:8] if isinstance(v, dict)]
    if sample:
        if any("kda" in v or "kp" in v for v in sample) and any("title" in v for v in sample):
            return "champion-stats"
        if any("winRate" in v or "tier" in v or "slug" in v for v in sample):
            return "augments-brief"
    return None


def validate_data(kind, obj):
    if kind == "augments-brief":
        if not obj:
            raise ValueError("海克斯资料为空")
        return f"海克斯资料 {len(obj)} 条"
    if kind == "champion-stats":
        if not obj:
            raise ValueError("英雄资料为空")
        return f"英雄资料 {len(obj)} 位"
    if kind == "augment-ratings":
        if not obj.get("global"):
            raise ValueError("评级资料为空")
        return f"海克斯评级 {len(obj.get('global') or {})} 条"
    if kind == "catalog":
        return f"目录数据 v{obj.get('version', '')}"
    raise ValueError("无法识别的资料文件")


def apply_json_kind(data_dir: Path, kind, obj, applied):
    msg = validate_data(kind, obj)
    write_json(data_dir / f"{kind}.json", obj)
    applied.append(msg)


def import_single_json(root: Path, file_path: Path, result):
    data_dir = root / "data"
    try:
        obj = json.loads(file_path.read_text(encoding="utf-8-sig"))
    except Exception as e:
        raise ValueError(f"JSON 解析失败：{e}")
    kind = identify_json(obj)
    if not kind:
        raise ValueError("无法识别的资料文件（需为海克斯/英雄资料 JSON）")
    applied = []
    apply_json_kind(data_dir, kind, obj, applied)
    result.update({"ok": True, "message": "已导入 " + "；".join(applied) + "（旧版已覆盖）", "applied": applied})


def import_loose_zip(root: Path, zf: zipfile.ZipFile, result):
    data_dir = root / "data"
    applied = []
    for name in zf.namelist():
        if not name.lower().endswith(".json") or name.endswith("/"):
            continue
        if name.lower().endswith("snapshot.json"):
            continue
        try:
            obj = json.loads(zf.read(name).decode("utf-8-sig"))
        except Exception:
            continue
        kind = identify_json(obj)
        if not kind:
            continue
        try:
            apply_json_kind(data_dir, kind, obj, applied)
        except Exception:
            continue
    if not applied:
        raise ValueError("压缩包内未找到可导入的资料文件")
    result.update({"ok": True, "message": "已导入 " + "；".join(applied) + "（旧版已覆盖）", "applied": applied})


def import_official_pack(root: Path, zf: zipfile.ZipFile, stats_bytes, assets_bytes, res_bytes,
                         snapshot, result):
    global AUGMENTS_RES, CHAMPIONS_RES, CHAMP_NAMES
    data_dir = root / "data"
    assets_root = root / "assets" / "pack"

    # 1) 校验 sha256（快照里提供时）
    checks = []
    if isinstance(snapshot, dict):
        if isinstance(snapshot.get("stats"), dict) and snapshot["stats"].get("sha256"):
            checks.append(("stats.zip", snapshot["stats"]["sha256"], stats_bytes))
        if isinstance(snapshot.get("assets"), dict) and snapshot["assets"].get("sha256"):
            checks.append(("assets.zip", snapshot["assets"]["sha256"], assets_bytes))
        for r in snapshot.get("resources") or []:
            if isinstance(r, dict) and str(r.get("locale", "")).lower().startswith("zh-cn") and r.get("sha256"):
                checks.append(("resources-zh-CN.zip", r["sha256"], res_bytes))
    for label, expect, raw in checks:
        if sha256(raw).lower() != str(expect).lower():
            raise ValueError(f"数据包校验失败：{label} 的 SHA256 不一致")

    # 2) 在内存里解析各个压缩包并构建派生数据
    stats_zf = zipfile.ZipFile(io.BytesIO(stats_bytes))
    res_zf = zipfile.ZipFile(io.BytesIO(res_bytes))
    assets_zf = zipfile.ZipFile(io.BytesIO(assets_bytes))

    AUGMENTS_RES = json.loads(res_zf.read(find_member_ci(res_zf, "zh-CN/resources/augments.json")).decode("utf-8-sig"))
    CHAMPIONS_RES = json.loads(res_zf.read(find_member_ci(res_zf, "zh-CN/resources/champions.json")).decode("utf-8-sig"))
    try:
        champion_skills = json.loads(res_zf.read(find_member_ci(res_zf, "zh-CN/resources/champion-skills.json")).decode("utf-8-sig"))
    except Exception:
        champion_skills = {}
    CHAMP_NAMES = {str(k): (v.get("name") or f"#{k}") for k, v in CHAMPIONS_RES.items()}

    rankings = json.loads(stats_zf.read(find_member_ci(stats_zf, "stats/all/champion-rankings.json")).decode("utf-8-sig")).get("rows") or []
    details = {}
    for n in stats_zf.namelist():
        nn = n.replace("\\", "/").lower()
        if "/champion-details/" in nn and "/all/" in nn and nn.endswith(".json"):
            cid = Path(nn).stem
            details[cid] = json.loads(stats_zf.read(n).decode("utf-8-sig"))

    ratings = build_ratings(AUGMENTS_RES, details)
    brief = build_brief(ratings)
    champ_stats = build_champion_stats(rankings, details, champion_skills)

    # 3) 全部构建成功后再落盘，避免半途失败污染旧数据
    data_dir.mkdir(parents=True, exist_ok=True)
    safe_extract(res_zf, data_dir / "resources")
    safe_extract(assets_zf, assets_root)
    (data_dir / "stats.zip").write_bytes(stats_bytes)
    if isinstance(snapshot, dict) and snapshot:
        write_json(data_dir / "snapshot.json", snapshot, pretty=True)

    write_json(data_dir / "augment-ratings.json", ratings)
    write_json(data_dir / "augments-brief.json", brief)
    write_json(data_dir / "champion-stats.json", champ_stats)

    icon_count = convert_icons(assets_zf, root, AUGMENTS_RES, CHAMPIONS_RES)

    ver = str(snapshot.get("gameVersion", "")) if isinstance(snapshot, dict) else ""
    date = str(snapshot.get("dataDate", "")) if isinstance(snapshot, dict) else ""
    ver_part = ("v" + ver if ver else "") + ((" · " if ver and date else "") + date if date else "")
    msg = f"已导入新版资料{f'（{ver_part}）' if ver_part else ''}：海克斯 {len(brief)} 条 / 英雄 {len(champ_stats)} 位"
    if icon_count < 0:
        msg += "；图标未刷新（当前 Python 缺少 Pillow）"
    result.update({
        "ok": True, "message": msg, "version": ver, "date": date,
        "augments": len(brief), "champions": len(champ_stats), "icons": icon_count,
    })


def import_file(root: Path, file_path: Path, result):
    data_dir = root / "data"
    data_dir.mkdir(parents=True, exist_ok=True)
    lower = file_path.name.lower()
    if lower.endswith(".json"):
        import_single_json(root, file_path, result)
        return
    if not lower.endswith(".zip"):
        raise ValueError("请选择 .zip 离线数据包或 .json 资料文件")
    with zipfile.ZipFile(file_path) as zf:
        names = zf.namelist()
        stats_name = find_member(names, "stats.zip")
        assets_name = find_member(names, "assets.zip")
        res_name = find_member(names, "resources-zh-CN.zip")
        snap_name = find_member(names, "snapshot.json")
        if stats_name and assets_name and res_name:
            snapshot = {}
            if snap_name:
                try:
                    snapshot = json.loads(zf.read(snap_name).decode("utf-8-sig"))
                except Exception:
                    snapshot = {}
            import_official_pack(root, zf, zf.read(stats_name), zf.read(assets_name), zf.read(res_name), snapshot, result)
        elif snap_name and not stats_name:
            raise ValueError("数据包不完整：缺少 stats.zip / assets.zip / resources-zh-CN.zip")
        else:
            import_loose_zip(root, zf, result)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--file", required=True)
    args = ap.parse_args()
    root = Path(args.root).resolve()
    file_path = Path(args.file).resolve()
    result = {"ok": False, "message": ""}
    try:
        if not file_path.exists():
            raise ValueError("文件不存在")
        import_file(root, file_path, result)
    except Exception as e:
        result = {"ok": False, "message": str(e) or "导入失败"}
    # 始终写结果，原生程序据此提示
    try:
        out = root / "data" / "_import-result.json"
        out.parent.mkdir(parents=True, exist_ok=True)
        write_json(out, result)
    except Exception:
        pass
    print(json.dumps(result, ensure_ascii=False))
    sys.exit(0 if result.get("ok") else 1)


if __name__ == "__main__":
    main()
