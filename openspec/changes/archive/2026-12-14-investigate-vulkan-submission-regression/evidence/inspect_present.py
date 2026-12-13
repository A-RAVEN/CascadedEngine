"""Reconstruct the GPU command-buffer gaps inside Mesh3D's presentation graph."""
import argparse
from bisect import bisect_right
import csv
import gzip
from pathlib import Path
import sqlite3
import statistics


def analyze(db):
    names = dict(db.execute("SELECT id,value FROM StringIds"))
    ranges = list(db.execute("SELECT start,end,globalTid FROM NVTX_EVENTS WHERE text='steady' ORDER BY start"))
    if len(ranges) != 1000:
        raise ValueError('not a steady Mesh3D capture')
    starts = [a for a, _, _ in ranges]
    graphs = {}
    for start, end, tid in db.execute("SELECT start,end,globalTid FROM NVTX_EVENTS WHERE text='presentGraph'"):
        i = bisect_right(starts, start) - 1
        if i >= 0 and end <= ranges[i][1] and tid == ranges[i][2]:
            if i in graphs:
                raise ValueError('duplicate presentation graph')
            graphs[i] = (start, end)
    workloads = {key: (a, b) for key, a, b in db.execute(
        "SELECT correlationId,start,end FROM VULKAN_WORKLOAD WHERE textId IS NULL")}
    frames = [dict(buffers=[], submit=0, wait=0, present=0, submits=0, waits=0) for _ in ranges]
    for a, b, tid, name, first, last in db.execute(
            "SELECT start,end,globalTid,nameId,correlationId,endCorrelationId FROM VULKAN_API ORDER BY start"):
        i = bisect_right(starts, a) - 1
        if i not in graphs or tid != ranges[i][2] or not graphs[i][0] <= a <= b <= graphs[i][1]:
            continue
        row = frames[i]
        if names[name] == 'vkQueueSubmit':
            row['submit'] += b-a
            row['submits'] += 1
            row['buffers'].extend(workloads[k] for k in range(first, last+1))
        elif names[name] == 'vkWaitForFences':
            row['wait'] += b-a
            row['waits'] += 1
        elif names[name] == 'vkQueuePresentKHR':
            row['present'] += b-a
    for i, row in enumerate(frames):
        spans = row.pop('buffers')
        if len(spans) != 3 or row['submits'] != row['waits'] or not row['present']:
            raise ValueError(f'incomplete presentation data at {i}')
        row['gap'] = sum(max(0, y[0]-x[1]) for x, y in zip(spans, spans[1:]))
        row['span'] = spans[-1][1] - spans[0][0]
        row['graph'] = graphs[i][1] - graphs[i][0]
    return frames


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('database', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    db = sqlite3.connect(args.database.resolve().as_uri() + '?mode=ro', uri=True)
    rows = analyze(db)
    db.close()
    with gzip.open(args.output, 'wt', newline='') as f:
        writer = csv.DictWriter(f, list(rows[0]), lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)
    print({k: statistics.median(row[k] for row in rows) for k in rows[0]})
