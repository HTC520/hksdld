#!/usr/bin/env python3
"""本地 ONNX 视觉识别 worker：YOLO 海克斯卡牌检测 + PP-OCRv6 文本识别。

通过 stdin/stdout JSON 行与 Electron 主进程通信，模型只加载一次。
纯本地推理，不联网、不调用大模型。
"""
import base64
import difflib
import io
import json
import os
import re
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# 优先使用项目内置的 ONNX Runtime / OpenCV / NumPy，保证便携性
VENDOR = os.path.join(ROOT, 'vendor', 'py')
if os.path.isdir(VENDOR):
    sys.path.insert(0, VENDOR)

import cv2
import numpy as np
import onnxruntime as ort
from PIL import Image

MODELS = os.path.join(ROOT, 'models')
RATINGS = os.path.join(ROOT, 'data', 'augment-ratings.json')


def log(msg):
    print(f'[vision] {msg}', file=sys.stderr, flush=True)


class VisionEngine:
    def __init__(self):
        opts = ort.SessionOptions()
        # 低配优先：限制 ONNX 推理线程，避免抢占游戏帧率
        opts.intra_op_num_threads = max(1, min(2, os.cpu_count() or 2))
        self.detector = ort.InferenceSession(os.path.join(MODELS, 'augment-card-detector.onnx'), opts, providers=['CPUExecutionProvider'])
        self.ocr_det = ort.InferenceSession(os.path.join(MODELS, 'PP-OCRv6_det_small.onnx'), opts, providers=['CPUExecutionProvider'])
        self.ocr_rec = ort.InferenceSession(os.path.join(MODELS, 'PP-OCRv6_small_rec.onnx'), opts, providers=['CPUExecutionProvider'])
        with open(os.path.join(MODELS, 'ocr-ctc-labels.json'), encoding='utf-8') as f:
            self.labels = json.load(f)
        with open(RATINGS, encoding='utf-8') as f:
            self.ratings = json.load(f)['global']
        self.names = {a['name']: aid for aid, a in self.ratings.items() if a.get('name')}
        self.norm_names = [(self._norm(n), aid, n) for n, aid in self.names.items()]
        champ_file = os.path.join(ROOT, 'data', 'resources', 'zh-CN', 'resources', 'champions.json')
        with open(champ_file, encoding='utf-8') as f:
            self.champions = json.load(f)
        self.champ_names = [(self._norm(v.get('name', '')), cid, v.get('name', '')) for cid, v in self.champions.items() if v.get('name')]
        log('models loaded')

    @staticmethod
    def _norm(s):
        return re.sub(r'[\s\W_]+', '', str(s or '')).lower()

    def match_augment(self, text):
        """将 OCR 文本与海克斯词库模糊匹配，返回最佳 (id, name, 相似度)。"""
        q = self._norm(text)
        if not q:
            return None
        best = (0.0, None, None)
        for norm_name, aid, name in self.norm_names:
            if not norm_name:
                continue
            if norm_name == q:
                return {'id': aid, 'name': name, 'score': 1.0, 'method': 'exact'}
            if norm_name in q or q in norm_name:
                ratio = min(len(norm_name), len(q)) / max(len(norm_name), len(q))
                if ratio > best[0]:
                    best = (ratio, aid, name)
            elif abs(len(norm_name) - len(q)) <= max(2, len(q) // 2):
                ratio = difflib.SequenceMatcher(None, norm_name, q).ratio()
                if ratio > best[0]:
                    best = (ratio, aid, name)
        if best[0] >= 0.55:
            return {'id': best[1], 'name': best[2], 'score': round(best[0], 3), 'method': 'fuzzy'}
        return None

    def match_champion(self, text):
        """将 OCR 文本与英雄名精确/高相似度匹配，返回 (id, name, 相似度)。"""
        q = self._norm(text)
        if not q or len(q) < 2:
            return None
        for norm_name, cid, name in self.champ_names:
            if norm_name == q:
                return {'id': cid, 'name': name, 'score': 1.0, 'method': 'exact'}
        best = (0.0, None, None)
        for norm_name, cid, name in self.champ_names:
            if not norm_name or abs(len(norm_name) - len(q)) > 2:
                continue
            ratio = difflib.SequenceMatcher(None, norm_name, q).ratio()
            if ratio > best[0]:
                best = (ratio, cid, name)
        if best[0] >= 0.85:
            return {'id': best[1], 'name': best[2], 'score': round(best[0], 3), 'method': 'fuzzy'}
        return None

    def detect_heroes(self, img, thresh=0.25, box_thresh=0.45):
        """整屏/区域 OCR 识别候选英雄名，按屏幕 x 坐标从左到右返回。"""
        t0 = time.time()
        boxes = self.detect_text_boxes(img, thresh=thresh, box_thresh=box_thresh)
        hits = {}
        lines = []
        for tb in boxes:
            text = self.recognize_text(img, tb['quad'])
            if not text:
                continue
            m = self.match_champion(text)
            lines.append({'text': text, 'box': [round(v, 1) for v in tb['bbox']], 'score': tb['score'], 'match': m})
            if m:
                x1, y1, x2, y2 = tb['bbox']
                prev = hits.get(m['id'])
                conf = m['score'] * tb['score']
                if not prev or conf > prev['conf']:
                    hits[m['id']] = {'id': m['id'], 'name': m['name'], 'bbox': [round(v, 1) for v in tb['bbox']],
                                     'cx': round((x1 + x2) / 2, 1), 'cy': round((y1 + y2) / 2, 1),
                                     'text': text, 'conf': round(conf, 3)}
        heroes = sorted(hits.values(), key=lambda h: (h['cx'], h['cy']))[:6]
        return {'heroes': heroes, 'lines': lines[:40], 'elapsedMs': round((time.time() - t0) * 1000)}

    @staticmethod
    def letterbox(img, size=640):
        h, w = img.shape[:2]
        scale = min(size / w, size / h)
        nw, nh = int(round(w * scale)), int(round(h * scale))
        resized = cv2.resize(img, (nw, nh), interpolation=cv2.INTER_LINEAR)
        canvas = np.full((size, size, 3), 114, dtype=np.uint8)
        dx, dy = (size - nw) // 2, (size - nh) // 2
        canvas[dy:dy + nh, dx:dx + nw] = resized
        return canvas, scale, dx, dy

    @staticmethod
    def nms(boxes, scores, iou_thresh=0.45):
        if len(boxes) == 0:
            return []
        order = np.argsort(-np.asarray(scores))
        keep = []
        while len(order):
            i = int(order[0])
            keep.append(i)
            if len(order) == 1:
                break
            box = boxes[i]
            rest = boxes[order[1:]]
            x1 = np.maximum(box[0], rest[:, 0])
            y1 = np.maximum(box[1], rest[:, 1])
            x2 = np.minimum(box[2], rest[:, 2])
            y2 = np.minimum(box[3], rest[:, 3])
            inter = np.maximum(0, x2 - x1) * np.maximum(0, y2 - y1)
            area = (box[2] - box[0]) * (box[3] - box[1])
            area_r = (rest[:, 2] - rest[:, 0]) * (rest[:, 3] - rest[:, 1])
            iou = inter / np.maximum(1e-6, area + area_r - inter)
            order = order[1:][iou < iou_thresh]
        return keep

    def detect_cards(self, img, conf_thresh=0.25, iou_thresh=0.45):
        lb, scale, dx, dy = self.letterbox(img, 640)
        x = lb[:, :, ::-1].astype(np.float32) / 255.0  # BGR -> RGB
        x = np.transpose(x, (2, 0, 1))[None, ...]
        out = self.detector.run(None, {self.detector.get_inputs()[0].name: x})[0][0]  # [5, 8400]
        cx, cy, w, h, conf = out
        mask = conf >= conf_thresh
        boxes, scores = [], []
        for i in np.where(mask)[0]:
            x1 = (cx[i] - w[i] / 2 - dx) / scale
            y1 = (cy[i] - h[i] / 2 - dy) / scale
            x2 = (cx[i] + w[i] / 2 - dx) / scale
            y2 = (cy[i] + h[i] / 2 - dy) / scale
            boxes.append([max(0, x1), max(0, y1), min(img.shape[1], x2), min(img.shape[0], y2)])
            scores.append(float(conf[i]))
        boxes = np.asarray(boxes, dtype=np.float32).reshape(-1, 4)
        keep = self.nms(boxes, scores, iou_thresh)
        result = []
        for i in keep:
            x1, y1, x2, y2 = boxes[i]
            if x2 - x1 > 20 and y2 - y1 > 20:
                result.append({'bbox': [round(float(v), 1) for v in (x1, y1, x2, y2)], 'conf': round(scores[i], 3)})
        result.sort(key=lambda b: b['bbox'][0])
        return result

    @staticmethod
    def _det_resize(img, limit_side=960):
        h, w = img.shape[:2]
        ratio = min(limit_side / max(h, w), 1.0)
        nw, nh = max(32, int(w * ratio) // 32 * 32), max(32, int(h * ratio) // 32 * 32)
        return cv2.resize(img, (nw, nh), interpolation=cv2.INTER_LINEAR), (w / nw, h / nh)

    @staticmethod
    def _unclip(box, ratio=1.5):
        pts = np.asarray(box, dtype=np.float32)
        cx, cy = pts.mean(axis=0)
        d = pts - np.array([cx, cy], dtype=np.float32)
        dist = np.linalg.norm(d, axis=1)
        near = np.argsort(dist)[:2]
        edge = np.linalg.norm(d[near[0]] - d[near[1]])
        area = abs(cv2.contourArea(pts))
        perimeter = cv2.arcLength(pts.reshape(-1, 1, 2), True)
        expanded = area * ratio / max(1e-6, perimeter) + edge / 2
        scale = (dist + expanded) / np.maximum(1e-6, dist)
        return (np.array([cx, cy], dtype=np.float32) + d * scale[:, None]).astype(np.float32)

    def detect_text_boxes(self, crop, thresh=0.3, box_thresh=0.5):
        resized, (sx, sy) = self._det_resize(crop)
        x = (resized.astype(np.float32) / 255.0 - 0.5) / 0.5
        x = np.transpose(x, (2, 0, 1))[None, ...]
        prob = self.ocr_det.run(None, {self.ocr_det.get_inputs()[0].name: x})[0][0, 0]
        binary = (prob >= thresh).astype(np.uint8)
        contours, _ = cv2.findContours(binary, cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
        boxes = []
        H, W = prob.shape
        for cnt in contours:
            if cnt.shape[0] < 3:
                continue
            area = abs(cv2.contourArea(cnt))
            if area < 12:
                continue
            pts = cnt.reshape(-1, 2).astype(np.float32)
            rect = cv2.minAreaRect(pts)
            rw, rh = rect[1]
            if min(rw, rh) < 4 or max(rw, rh) < 10:
                continue
            score = float(prob[binary > 0].mean()) if (binary > 0).any() else 0.0
            # 用轮廓实际区域的平均概率作为置信度
            mask = np.zeros((H, W), dtype=np.uint8)
            cv2.drawContours(mask, [cnt.astype(np.int32)], -1, 1, -1)
            score = float(prob[mask > 0].mean())
            if score < box_thresh:
                continue
            quad = self._unclip(cv2.boxPoints(rect))
            quad[:, 0] *= sx
            quad[:, 1] *= sy
            quad = np.clip(quad, [0, 0], [crop.shape[1] - 1, crop.shape[0] - 1])
            x1, y1 = quad.min(axis=0)
            x2, y2 = quad.max(axis=0)
            boxes.append({'quad': quad, 'bbox': [float(x1), float(y1), float(x2), float(y2)], 'score': round(score, 3)})
        boxes.sort(key=lambda b: (round(b['bbox'][1] / 20), b['bbox'][0]))
        return boxes

    def recognize_text(self, crop, quad):
        pts = np.asarray(quad, dtype=np.float32)
        rect = cv2.minAreaRect(pts)
        (cx, cy), (rw, rh), angle = rect
        if rh > rw:
            rw, rh = rh, rw
            angle += 90
        if rw < 2 or rh < 2:
            return ''
        # 旋转校正到水平
        M = cv2.getRotationMatrix2D((cx, cy), angle, 1.0)
        rotated = cv2.warpAffine(crop, M, (crop.shape[1], crop.shape[0]), flags=cv2.INTER_LINEAR, borderValue=(0, 0, 0))
        x1 = max(0, int(cx - rw / 2))
        y1 = max(0, int(cy - rh / 2))
        x2 = min(rotated.shape[1], int(cx + rw / 2) + 1)
        y2 = min(rotated.shape[0], int(cy + rh / 2) + 1)
        line = rotated[y1:y2, x1:x2]
        if line.size == 0:
            return ''
        # 高度 48，宽度按比例（最长 640）
        h, w = line.shape[:2]
        tw = min(640, max(16, int(round(w * 48 / h))))
        line = cv2.resize(line, (tw, 48), interpolation=cv2.INTER_LINEAR)
        x = (line.astype(np.float32) / 255.0 - 0.5) / 0.5
        x = np.transpose(x, (2, 0, 1))[None, ...]
        out = self.ocr_rec.run(None, {self.ocr_rec.get_inputs()[0].name: x})[0][0]  # [T, 18710]
        idx = np.argmax(out, axis=1)
        chars = []
        prev = -1
        for i in idx:
            i = int(i)
            if i != prev and i != 0:
                ch = self.labels[i] if i < len(self.labels) else ''
                if ch != ' ':
                    chars.append(ch)
            prev = i
        return ''.join(chars).strip()

    def analyze(self, img, conf_thresh=0.25):
        t0 = time.time()
        cards = self.detect_cards(img, conf_thresh=conf_thresh)
        results = []
        for idx, card in enumerate(cards):
            x1, y1, x2, y2 = [int(round(v)) for v in card['bbox']]
            crop = img[max(0, y1):min(img.shape[0], y2), max(0, x1):min(img.shape[1], x2)]
            if crop.size == 0:
                continue
            lines = []
            match = None
            try:
                for tb in self.detect_text_boxes(crop):
                    text = self.recognize_text(crop, tb['quad'])
                    if not text:
                        continue
                    m = self.match_augment(text)
                    lines.append({'text': text, 'score': tb['score'], 'match': m})
                    if m and (match is None or m['score'] > match['score']):
                        match = m
            except Exception as e:
                log(f'ocr card {idx} failed: {e}')
            results.append({
                'index': idx,
                'bbox': card['bbox'],
                'cardConf': card['conf'],
                'ocrLines': lines,
                'augmentId': match['id'] if match else None,
                'augmentName': match['name'] if match else None,
                'matchScore': match['score'] if match else 0,
            })
        return {'cards': results, 'elapsedMs': round((time.time() - t0) * 1000)}


def load_image(req):
    if req.get('imagePath'):
        img = cv2.imread(req['imagePath'], cv2.IMREAD_COLOR)
        if img is None:
            raise RuntimeError(f'无法读取图片: {req["imagePath"]}')
        return img
    if req.get('imageBase64'):
        raw = base64.b64decode(req['imageBase64'])
        arr = np.frombuffer(raw, dtype=np.uint8)
        img = cv2.imdecode(arr, cv2.IMREAD_COLOR)
        if img is None:
            raise RuntimeError('无法解码图片数据')
        return img
    raise RuntimeError('缺少 imagePath 或 imageBase64')


def main():
    engine = None
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
            cmd = req.get('cmd')
            if cmd == 'init':
                engine = VisionEngine()
                resp = {'ok': True, 'models': 3, 'augments': len(engine.ratings)}
            elif cmd == 'analyze':
                if engine is None:
                    engine = VisionEngine()
                img = load_image(req)
                resp = {'ok': True, 'width': img.shape[1], 'height': img.shape[0],
                        **engine.analyze(img, conf_thresh=float(req.get('confThresh', 0.25)))}
            elif cmd == 'detect':
                if engine is None:
                    engine = VisionEngine()
                img = load_image(req)
                resp = {'ok': True, 'cards': engine.detect_cards(img, conf_thresh=float(req.get('confThresh', 0.25)))}
            elif cmd == 'heroes':
                if engine is None:
                    engine = VisionEngine()
                img = load_image(req)
                resp = {'ok': True, 'width': img.shape[1], 'height': img.shape[0],
                        **engine.detect_heroes(img, thresh=float(req.get('thresh', 0.25)),
                                               box_thresh=float(req.get('boxThresh', 0.45)))}
            elif cmd == 'ping':
                resp = {'ok': True, 'loaded': engine is not None}
            else:
                resp = {'ok': False, 'error': f'unknown cmd: {cmd}'}
        except Exception as e:
            import traceback
            log('error: ' + traceback.format_exc())
            resp = {'ok': False, 'error': str(e)}
        resp['id'] = req.get('id')
        sys.stdout.write(json.dumps(resp, ensure_ascii=False) + '\n')
        sys.stdout.flush()


if __name__ == '__main__':
    main()
