#!/usr/bin/env python3
"""从 data/stats.zip 与 resources 生成海克斯卡评级与推荐索引（纯统计，不含大模型）。"""
import collections
import json
import os
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, 'data')
RES = os.path.join(DATA, 'resources', 'zh-CN', 'resources')


def tooltip_text(tooltip):
    if not tooltip or not isinstance(tooltip.get('blocks'), list):
        return ''
    return ' '.join(
        ''.join(s.get('text') or s.get('label') or '' for s in (b.get('spans') or []))
        for b in tooltip['blocks']
    ).strip()


def main():
    with open(os.path.join(RES, 'augments.json'), encoding='utf-8') as f:
        augments = json.load(f)
    with open(os.path.join(RES, 'champions.json'), encoding='utf-8') as f:
        champions = json.load(f)

    zf = zipfile.ZipFile(os.path.join(DATA, 'stats.zip'))
    names = zf.namelist()
    detail_names = [n for n in names if '/champion-details/' in n and '/all/' in n]

    # 全局聚合：augmentWinRate / augmentRank / augmentTier 在所有英雄详情中完全一致
    global_rows = {}
    by_champion = {}
    combo_agg = collections.defaultdict(lambda: [0.0, 0])  # key -> [weighted winRate, sampleCount]
    best_champions = collections.defaultdict(list)

    for name in detail_names:
        cid = os.path.basename(name).split('.')[0]
        d = json.loads(zf.read(name))
        champ_win = (d.get('champion', {}).get('stats') or {}).get('winRate', 0.5)
        champ_name = (champions.get(cid) or {}).get('name', f'#{cid}')
        rows = []
        for row in (d.get('augments') or {}).get('all') or []:
            aid = str(row['id'])
            info = augments.get(aid, {})
            entry = {
                'id': aid,
                'rank': row.get('rank'),
                'tier': row.get('tier'),
                'winRate': row.get('winRate'),
                'augmentWinRate': row.get('augmentWinRate'),
                'augmentRank': row.get('augmentRank'),
                'augmentTier': row.get('augmentTier'),
                'sampleCount': row.get('sampleCount', 0),
                'pickRate': row.get('pickRate', 0),
                'availableStages': row.get('availableStages', []),
                'delta': round((row.get('winRate') or 0) - champ_win, 4),
            }
            rows.append(entry)

            # 贝叶斯收缩后的英雄适配评分（先验为海克斯全局胜率，k=400）
            n = row.get('sampleCount', 0) or 0
            prior = row.get('augmentWinRate') or 0.5
            entry['score'] = round(((row.get('winRate') or prior) * n + prior * 400) / (n + 400), 4)

            g = global_rows.setdefault(aid, {
                'id': aid,
                'name': info.get('name', f'#{aid}'),
                'slug': info.get('slug', ''),
                'icon': info.get('icon'),
                'rarity': info.get('rarity'),
                'tooltip': tooltip_text(info.get('tooltip')),
                'augmentWinRate': row.get('augmentWinRate'),
                'augmentRank': row.get('augmentRank'),
                'augmentTier': row.get('augmentTier'),
                'sampleCount': 0,
                'pickRate': 0,
                'championCount': 0,
                'availableStages': set(),
            })
            g['sampleCount'] += n
            g['pickRate'] += row.get('pickRate', 0)
            g['championCount'] += 1
            g['availableStages'].update(row.get('availableStages', []) or [])

            if n >= 500 and (row.get('winRate') or 0) >= 0.5:
                best_champions[aid].append({
                    'id': cid, 'name': champ_name,
                    'winRate': row.get('winRate'), 'sampleCount': n,
                    'delta': entry['delta'],
                })

        rows.sort(key=lambda r: (-(r['score'] or 0), -(r['sampleCount'] or 0)))
        by_champion[cid] = rows

        for combo in (d.get('augmentCombinations') or []):
            ids = sorted(str(x) for x in (combo.get('augmentIds') or []))
            if len(ids) != 2:
                continue
            key = '|'.join(ids)
            n = combo.get('sampleCount', 0) or 0
            agg = combo_agg[key]
            agg[0] += (combo.get('winRate') or 0.5) * n
            agg[1] += n

    for g in global_rows.values():
        g['availableStages'] = sorted(g['availableStages'])
        g['pickRate'] = round(g['pickRate'] / max(1, g['championCount']), 4)
        g['bestChampions'] = sorted(best_champions.get(g['id'], []), key=lambda x: (-x['winRate'], -x['sampleCount']))[:6]

    # 组合协同：全局加权胜率，按样本量过滤
    combinations = []
    for key, (wsum, n) in combo_agg.items():
        if n < 50:
            continue
        a, b = key.split('|')
        combinations.append({
            'ids': [a, b],
            'names': [global_rows.get(a, {}).get('name', f'#{a}'), global_rows.get(b, {}).get('name', f'#{b}')],
            'winRate': round(wsum / n, 4),
            'sampleCount': n,
        })
    combinations.sort(key=lambda x: (-x['winRate'], -x['sampleCount']))

    # 补齐资源中存在但统计中没有的海克斯
    for aid, info in augments.items():
        if aid not in global_rows:
            global_rows[aid] = {
                'id': aid, 'name': info.get('name', f'#{aid}'), 'slug': info.get('slug', ''),
                'icon': info.get('icon'), 'rarity': info.get('rarity'),
                'tooltip': tooltip_text(info.get('tooltip')),
                'augmentWinRate': None, 'augmentRank': None, 'augmentTier': None,
                'sampleCount': 0, 'pickRate': 0, 'championCount': 0,
                'availableStages': [], 'bestChampions': [],
            }

    out = {
        'source': 'data/stats.zip (all) + data/resources/zh-CN/resources/augments.json',
        'global': global_rows,
        'byChampion': by_champion,
        'combinations': combinations[:300],
    }
    target = os.path.join(DATA, 'augment-ratings.json')
    with open(target, 'w', encoding='utf-8') as f:
        json.dump(out, f, ensure_ascii=False, separators=(',', ':'))
    print(f'written {target}: {len(global_rows)} augments, {len(by_champion)} champions, {len(combinations)} combos, {os.path.getsize(target)/1e6:.2f} MB')


if __name__ == '__main__':
    main()
