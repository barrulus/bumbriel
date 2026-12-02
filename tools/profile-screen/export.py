#!/usr/bin/env python3
"""Export a screen-effect Tracy capture and summarize CPU/GPU zones per warmed phase."""
import argparse
import bisect
import csv
import json
from pathlib import Path
import statistics
import subprocess


def percentile(values, fraction):
    values = sorted(values)
    position = (len(values) - 1) * fraction
    left = int(position)
    right = min(left + 1, len(values) - 1)
    return values[left] + (values[right] - values[left]) * (position - left)


def read_rows(path):
    # Tracy 0.13 emits unquoted multiline zone text in the last column.
    # Reassemble continuation lines instead of misreading them as events.
    with path.open() as source:
        header = source.readline().rstrip('\n').split('\t')
        pending = None
        for line in source:
            fields = line.rstrip('\n').split('\t', len(header) - 1)
            if len(fields) == len(header):
                if pending is not None:
                    yield dict(zip(header, pending))
                pending = fields
            elif pending is not None:
                pending[-1] += '\n' + line.rstrip('\n')
            else:
                raise ValueError(f'Malformed export: {path}')
        if pending is not None:
            yield dict(zip(header, pending))


def phase_intervals(messages):
    opened, phases = {}, []
    for message in messages:
        label = message['MessageName']
        if label.startswith(('Tracy GPU query queue overflow', 'Tracy GPU timestamp disjoint')):
            raise ValueError(label)
        if label.startswith('BEGIN '):
            opened[label[6:]] = int(message['total_ns'])
        elif label.startswith('END '):
            name = label[4:]
            if name not in opened:
                raise ValueError(f'Unpaired phase end: {name}')
            phases.append((opened.pop(name), int(message['total_ns']), name))
    if opened or not phases:
        raise ValueError('Trace has missing or incomplete benchmark phases')
    return sorted(phases)


def summarize(directory):
    phases = phase_intervals(read_rows(directory / 'messages.tsv'))
    starts = [p[0] for p in phases]
    groups = {}
    for kind, filename, start_key, duration_key in (
            ('cpu', 'cpu-events.tsv', 'ns_since_start', 'exec_time_ns'),
            ('gpu', 'gpu-events.tsv', 'Time from start of program', 'GPU execution time')):
        for row in read_rows(directory / filename):
            start, duration = int(row[start_key]), int(row[duration_key])
            index = bisect.bisect_right(starts, start) - 1
            if index < 0 or duration < 0 or start + duration > phases[index][1]:
                continue
            groups.setdefault((phases[index][2], kind, row['name']), []).append(duration / 1e6)
    if not any(key[1] == 'gpu' for key in groups):
        raise ValueError('No GPU zones fell inside measured phases; inspect capture/GPU timestamp support')
    with (directory / 'zone-summary.csv').open('w') as output:
        writer = csv.writer(output)
        writer.writerow(['phase', 'domain', 'zone', 'count', 'mean_ms', 'median_ms', 'p95_ms', 'max_ms'])
        for key, values in sorted(groups.items()):
            writer.writerow([*key, len(values), statistics.mean(values), statistics.median(values),
                             percentile(values, .95), max(values)])
    return groups


def validate_gpu_zones(groups, phases):
    for _, _, phase in phases:
        required = ['fx_render_pass']
        if not phase.endswith('/off'):
            required += ['effect draw']
            if not any((phase, 'gpu', zone) in groups for zone in
                       ['in-place source copy', 'screen effect direct output']):
                raise ValueError(f'Missing measured screen-effect path in {phase}')
        for zone in required:
            if (phase, 'gpu', zone) not in groups:
                raise ValueError(f'Missing measured GPU zone {zone!r} in {phase}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    directory = args.directory.resolve()
    trace = directory / 'screen.tracy'
    for name, options in (
            ('cpu-events', ['-u']), ('cpu-self-events', ['-u', '-e']),
            ('gpu-events', ['-g']), ('messages', ['-m']),
            ('plots', ['-u', '-p', '-f', '__plots_only__'])):
        with (directory / f'{name}.tsv').open('w') as output, (directory / f'{name}-export.log').open('w') as log:
            subprocess.run(['tracy-csvexport-profile', '-s', '\t', *options, str(trace)],
                           stdout=output, stderr=log, check=True, timeout=180)
    groups = summarize(directory)
    phases = phase_intervals(read_rows(directory / 'messages.tsv'))
    validate_gpu_zones(groups, phases)
    print(f'Exported {len(groups)} per-phase zone summaries to {directory}/zone-summary.csv')
    print('Times are inclusive; do not add parent and child zones. GPU phase assignment uses Tracy timestamps.')


if __name__ == '__main__':
    main()
