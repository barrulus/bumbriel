"""Summarize aggregate counters and bounded presentation samples, without GPU queries."""
import bisect
import collections
import json
from pathlib import Path
import statistics


def presentation_summary(samples, windows, smoke=False):
    starts = [w[0] for w in windows]
    intervals, vblanks = [], collections.Counter()
    previous = None
    for sample in samples:
        if not sample['presented']:
            continue
        when = sample['when_ns']
        if not smoke and abs(sample['received_ns'] - when) > 1_000_000_000:
            raise ValueError('Presentation clock is not aligned with monotonic slide markers')
        index = bisect.bisect_right(starts, when) - 1
        if (previous is not None and index >= 0 and when <= windows[index][1]
                and previous['when_ns'] >= windows[index][0]):
            delta = when - previous['when_ns']
            if delta <= 0:
                raise ValueError('Non-increasing presentation timestamps')
            intervals.append(delta / 1e6)
            if sample['sequence'] and previous['sequence']:
                step = sample['sequence'] - previous['sequence']
                if step <= 0:
                    raise ValueError('Non-increasing presentation sequence')
                vblanks[step] += 1
        previous = sample
    ordered = sorted(intervals)
    if not ordered and not smoke:
        raise ValueError('No presentation intervals within animation interiors')
    p95 = None
    if ordered:
        position = (len(ordered) - 1) * .95
        left = int(position)
        p95 = ordered[left] + (ordered[min(left + 1, len(ordered) - 1)] - ordered[left]) * (position - left)
    return {'sampled_intervals': len(intervals),
            'mean_interval_ms': statistics.mean(intervals) if intervals else None,
            'p95_interval_ms': p95, 'vblank_steps': dict(vblanks),
            'two_or_more_vblank_intervals': sum(n for step, n in vblanks.items() if step > 1),
            'failed_presentations_in_phase': sum(not s['presented'] for s in samples)}


def validate_workspace_endpoints(record):
    # Every phase warms to workspace 2 and uses an even number of slides.
    # This catches endpoint changes from accidental input, not every possible
    # intervening gesture; raw input is deliberately not recorded.
    for key in ['outputs_before', 'outputs_after']:
        outputs = record[key]
        if len(outputs) != 1:
            raise ValueError(f"{record['phase']}: expected one output at {key}")
        output = outputs[0]
        if output['active_workspace'] != f"{output['name']}:2":
            raise ValueError(f"{record['phase']}: unexpected workspace at {key}; possible input interference")


def summarize(directory):
    directory = Path(directory)
    metadata = json.loads((directory / 'metadata.json').read_text())
    markers = json.loads((directory / 'markers.json').read_text())
    rows = []
    for record in json.loads((directory / 'phases.json').read_text()):
        validate_workspace_endpoints(record)
        before, after = record['before'], record['after']
        elapsed = (after['monotonic_ns'] - before['monotonic_ns']) / 1e9
        commits = sum(o['direct_scanout']['commits'] for o in record['outputs_after']) - sum(
            o['direct_scanout']['commits'] for o in record['outputs_before'])
        if elapsed <= 0 or commits <= 0:
            raise ValueError('Measurement has no elapsed time or output commits')
        cpu_ms = 1000 * (after['cpu_ticks'] - before['cpu_ticks']) / metadata['clock_ticks_per_second']
        stable = before['drm_clients'].keys() == after['drm_clients'].keys()
        engines = collections.Counter()
        if stable:
            for client, counters in after['drm_clients'].items():
                for engine, value in counters.items():
                    delta = value - before['drm_clients'][client].get(engine, value)
                    if delta < 0:
                        raise ValueError('DRM engine counter reset during measurement')
                    engines[engine] += delta / 1e6
        windows = sorted((m['monotonic_ns'] + 50_000_000, m['monotonic_ns'] + 400_000_000)
                         for m in markers if m['label'].startswith(f"SLIDE {record['phase']}/"))
        if record['presentation']['tracy_enabled']:
            raise ValueError('Expected a Tracy-disabled compositor')
        presentations = {}
        for output in record['presentation']['outputs']:
            if output['overflow']:
                raise ValueError('Presentation sample buffer overflowed')
            presentations[output['name']] = presentation_summary(output['samples'], windows, metadata['smoke_only'])
        if not presentations:
            raise ValueError('No output presentation records')
        rows.append({'phase': record['phase'], 'elapsed_seconds': elapsed,
                     'background_updates': record.get('background_updates', 0), 'output_commits': commits,
                     'cpu_ms_per_commit': cpu_ms / commits,
                     'drm_clients_stable': stable,
                     'engine_ms_per_commit': {k: v / commits for k, v in engines.items()} if stable else None,
                     'engine_utilization_percent': {k: v / (10 * elapsed) for k, v in engines.items()} if stable else None,
                     'presentation': presentations})
    result = {'note': 'Engine times are aggregate work per output commit, not individual GPU frame latency. '
                      'Presentation intervals use only 50..400 ms after each slide; deliberate idle gaps are excluded.',
              'smoke_only': metadata['smoke_only'], 'phases': rows}
    (directory / 'native-summary.json').write_text(json.dumps(result, indent=2))
    return result
