#!/usr/bin/env python3
import re
import statistics
import sys
from pathlib import Path

if len(sys.argv) < 2:
    print('usage: tools/profile_summary.py LOGFILE')
    sys.exit(2)

path = Path(sys.argv[1])
text = path.read_text(errors='ignore').splitlines()

fps = []
records = []
cur = None
unimpl = {}
fallback = {}
for line in text:
    m = re.search(r'gles1vk-profile: fps=([0-9.]+) avg=([0-9.]+)ms frames=(\d+) total=(\d+) gpu=(\d+) cpu=(\d+) tex_gpu=(\d+)/(\d+)b fb=(\d+)/(\d+)b', line)
    if m:
        fps.append({
            'fps': float(m.group(1)), 'avg_ms': float(m.group(2)), 'frames': int(m.group(3)),
            'total': int(m.group(4)), 'gpu': int(m.group(5)), 'cpu': int(m.group(6)),
            'tex_uploads': int(m.group(7)), 'tex_bytes': int(m.group(8)),
            'fb_uploads': int(m.group(9)), 'fb_bytes': int(m.group(10)),
        })
        continue
    m = re.search(r'gles1vk-profile: frames=(\d+) wall=([0-9.]+)ms .* gpu=(\d+) cpu=(\d+) .* gpu_uploads=(\d+)/(\d+)b', line)
    if m:
        cur = {'frame': int(m.group(1)), 'wall': float(m.group(2)), 'gpu': int(m.group(3)), 'cpu': int(m.group(4)), 'gpu_uploads': int(m.group(5)), 'gpu_bytes': int(m.group(6))}
        continue
    if cur and line.startswith('gles1vk-profile: time '):
        for key in ['vk_queue', 'gpu_buffer', 'tex_shadow', 'tex_gpu', 'fb_convert', 'fb_upload', 'acquire', 'submit_wait', 'queue_present', 'wait_idle']:
            mm = re.search(key + r'=([0-9.]+)ms', line)
            if mm:
                cur[key] = float(mm.group(1))
        continue
    if cur and line.startswith('gles1vk-profile: texture '):
        mm = re.search(r'shadow_uploads=(\d+)/(\d+)b gpu_uploads=(\d+)/(\d+)b framebuffer_copies=(\d+)/(\d+)b', line)
        if mm:
            cur.update({'shadow_uploads': int(mm.group(1)), 'shadow_bytes': int(mm.group(2)), 'tex_uploads': int(mm.group(3)), 'tex_bytes': int(mm.group(4)), 'fb_copies': int(mm.group(5)), 'fb_bytes': int(mm.group(6))})
        records.append(cur)
        cur = None
        continue
    if 'gles1vk-unimplemented:' in line:
        reason = re.search(r'reason=([^ ]+)', line)
        unimpl[reason.group(1) if reason else 'unknown'] = unimpl.get(reason.group(1) if reason else 'unknown', 0) + 1
    if 'fallback_reasons' in line:
        for name, count in re.findall(r'([A-Za-z0-9_./+-]+)=([0-9]+)', line):
            fallback[name] = fallback.get(name, 0) + int(count)

print(f'log={path}')
if fps:
    vals = [x['fps'] for x in fps]
    print(f'fps_reports={len(vals)} min={min(vals):.2f} median={statistics.median(vals):.2f} max={max(vals):.2f}')
    print('last_fps_reports:')
    for row in fps[-10:]:
        print(f"  fps={row['fps']:.2f} avg_ms={row['avg_ms']:.3f} total={row['total']} gpu={row['gpu']} cpu={row['cpu']} tex={row['tex_uploads']}/{row['tex_bytes']}b fb={row['fb_uploads']}/{row['fb_bytes']}b")
if records:
    print(f'frame_records={len(records)}')
    for key in ['wall', 'tex_gpu', 'gpu_buffer', 'tex_shadow', 'vk_queue', 'acquire', 'submit_wait', 'fb_convert', 'fb_upload']:
        vals = [r.get(key, 0.0) for r in records]
        print(f'{key}_ms avg={statistics.mean(vals):.3f} p95={statistics.quantiles(vals, n=20)[-1]:.3f} max={max(vals):.3f}')
    by_bytes = {}
    for r in records:
        b = r.get('tex_bytes', 0)
        by_bytes[b] = by_bytes.get(b, 0) + 1
    print('texture_upload_bytes_histogram:')
    for b, n in sorted(by_bytes.items(), key=lambda kv: (-kv[1], kv[0]))[:12]:
        print(f'  {b} bytes: {n} frames')
    slow = sorted(records, key=lambda r: r.get('wall', 0.0), reverse=True)[:10]
    print('slowest_frames:')
    for r in slow:
        print(f"  frame={r.get('frame')} wall={r.get('wall',0):.3f} tex_gpu={r.get('tex_gpu',0):.3f} tex={r.get('tex_uploads',0)}/{r.get('tex_bytes',0)}b gpu={r.get('gpu')} cpu={r.get('cpu')} acquire={r.get('acquire',0):.3f} submit_wait={r.get('submit_wait',0):.3f}")
if fallback:
    print('fallback_reasons:')
    for k, v in sorted(fallback.items(), key=lambda kv: -kv[1]):
        print(f'  {k}: {v}')
if unimpl:
    print('unimplemented_reasons:')
    for k, v in sorted(unimpl.items(), key=lambda kv: -kv[1]):
        print(f'  {k}: {v}')
